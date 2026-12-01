// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Architecture (mirrors Silicate's FFmpeg pipeline: encoders -> interleaving
// muxer):
//
//   GL thread --raw BGRA frames--> [worker] --VTCompressionSession (HW H.264/HEVC)
//                                     |            |
//                                     |   compressed samples (small, queued freely)
//   GL thread --PCM audio-----------> [worker] --> AVAssetWriter (passthrough video
//                                                   + AAC audio), appended in PTS order
//
// Why not let AVAssetWriter encode the video itself: with two inputs it
// interleaves media in ~0.5 s chunks and stops accepting raw video until the
// audio has caught up to the next chunk boundary. In a render the audio only
// exists once the game has advanced, and the game can only advance when the
// video ring has room - a deadlock (reproduced in the simulator harness).
// Compressed video is tiny, so here it simply waits in a queue instead.
#include "encoder.hpp"

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreMedia/CoreMedia.h>
#import <Foundation/Foundation.h>
#import <VideoToolbox/VideoToolbox.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <limits>
#include <mutex>
#include <thread>
#include <vector>

namespace quartz {
    namespace {
        constexpr int kLogInfo = 0;
        constexpr int kLogWarn = 1;
        constexpr int kLogError = 2;

        struct RawFrame {
            CVPixelBufferRef buffer = nullptr;
            int64_t frame = 0;
        };

        struct AudioItem {
            std::vector<float> stereo;  // interleaved L/R
            int64_t firstSample = 0;
        };

        std::string describe(NSError* error) {
            if (!error) return "unknown error";
            NSString* text = [NSString stringWithFormat:@"%@ (%@ %ld)", error.localizedDescription ?: @"",
                                                        error.domain, (long)error.code];
            if (NSError* underlying = error.userInfo[NSUnderlyingErrorKey]) {
                text = [text stringByAppendingFormat:@" <- %@ (%@ %ld)", underlying.localizedDescription ?: @"",
                                                     underlying.domain, (long)underlying.code];
            }
            return text.UTF8String ?: "unknown error";
        }

        // FMOD channel order: FL FR C LFE SL SR [BL BR]
        void downmixToStereo(float const* in, size_t frames, int channels, std::vector<float>& out) {
            out.resize(frames * 2);
            if (channels <= 0) {
                std::fill(out.begin(), out.end(), 0.f);
                return;
            }
            constexpr float k = 0.70710678f;
            for (size_t i = 0; i < frames; ++i) {
                float const* f = in + i * static_cast<size_t>(channels);
                float l, r;
                if (channels == 1) {
                    l = r = f[0];
                } else {
                    l = f[0];
                    r = f[1];
                    if (channels >= 3) {
                        l += k * f[2];
                        r += k * f[2];
                    }
                    if (channels >= 6) {
                        l += k * f[4];
                        r += k * f[5];
                    }
                    if (channels >= 8) {
                        l += k * f[6];
                        r += k * f[7];
                    }
                }
                out[i * 2] = std::clamp(l, -1.f, 1.f);
                out[i * 2 + 1] = std::clamp(r, -1.f, 1.f);
            }
        }

        void setProperty(VTCompressionSessionRef session, CFStringRef key, CFTypeRef value,
                         VideoEncoder::LogFn const& log, char const* name) {
            OSStatus st = VTSessionSetProperty(session, key, value);
            if (st != noErr && log) {
                log(kLogWarn, std::string("[encoder] could not set ") + name + " (" + std::to_string(st) + ")");
            }
        }
    }

    class AVEncoder final : public VideoEncoder {
       public:
        AVEncoder(EncoderConfig config, LogFn log) : m_config(std::move(config)), m_log(std::move(log)) {}

        ~AVEncoder() override {
            if (m_thread.joinable()) {
                {
                    std::lock_guard lock(m_mutex);
                    if (!m_finishRequested) m_cancelRequested = true;
                }
                m_cv.notify_all();
                m_thread.join();
            }
            this->dropQueues();
            if (m_session) {
                VTCompressionSessionInvalidate(m_session);
                CFRelease(m_session);
            }
            if (m_pool) CVPixelBufferPoolRelease(m_pool);
            if (m_audioFormat) CFRelease(m_audioFormat);
        }

        bool setup(std::string& error);

        CVPixelBufferPoolRef pixelBufferPool() const override { return m_pool; }

        void pushVideo(CVPixelBufferRef buffer, int64_t frameIndex) override {
            if (!buffer) return;
            {
                std::lock_guard lock(m_mutex);
                if (!m_finishRequested && !m_cancelRequested && !m_failed) {
                    m_raw.push_back({buffer, frameIndex});
                    buffer = nullptr;
                    if (frameIndex > m_videoPushedFrame) m_videoPushedFrame = frameIndex;
                }
                m_events++;
            }
            if (buffer) {
                CVPixelBufferRelease(buffer);
                m_videoCompleted.fetch_add(1, std::memory_order_release);
            }
            m_cv.notify_all();
        }

        void pushAudio(float const* interleaved, size_t frames, int64_t firstSample) override {
            if (!m_audioInput || !interleaved || frames == 0) return;
            AudioItem item;
            item.firstSample = firstSample;
            downmixToStereo(interleaved, frames, m_config.audioInputChannels, item.stereo);
            {
                std::lock_guard lock(m_mutex);
                if (m_finishRequested || m_cancelRequested || m_failed) return;
                m_audioPushedEnd = std::max<int64_t>(m_audioPushedEnd, firstSample + static_cast<int64_t>(frames));
                m_audio.push_back(std::move(item));
                m_events++;
            }
            m_cv.notify_all();
        }

        // frames the video encoder is done with (their pixel buffers are free)
        int64_t videoFramesWritten() const override { return m_videoCompleted.load(std::memory_order_acquire); }

        bool hasFailed() const override { return m_failed.load(); }

        std::string errorMessage() const override {
            std::lock_guard lock(m_mutex);
            return m_error;
        }

        void finish(DoneFn done) override {
            bool alreadyDone = false;
            std::string error;
            {
                std::lock_guard lock(m_mutex);
                if (m_finishRequested || m_cancelRequested) return;
                m_finishRequested = true;
                m_events++;
                if (m_workerExited) {
                    // the worker stopped on its own (failure): report right away
                    alreadyDone = true;
                    error = m_error.empty() ? "The encoder stopped unexpectedly" : m_error;
                } else {
                    m_doneFn = std::move(done);
                }
            }
            if (alreadyDone) {
                if (done) done(false, error);
                return;
            }
            m_cv.notify_all();
        }

        void cancel() override {
            {
                std::lock_guard lock(m_mutex);
                m_cancelRequested = true;
                m_events++;
            }
            m_cv.notify_all();
        }

        bool isDone() const override { return m_done.load(); }

       private:
        static void compressionCallback(void* refcon, void* frameRefcon, OSStatus status, VTEncodeInfoFlags flags,
                                        CMSampleBufferRef sample);
        void threadMain();
        bool startWriter(CMSampleBufferRef firstSample);
        bool appendVideo(CMSampleBufferRef sample);
        bool appendAudio(AudioItem& item);
        bool appendSilence(int64_t frames);
        void fail(std::string message);
        void dropQueues();
        void log(int level, std::string const& message) const {
            if (m_log) m_log(level, message);
        }

        EncoderConfig m_config;
        LogFn m_log;

        VTCompressionSessionRef m_session = nullptr;
        AVAssetWriter* m_writer = nil;
        AVAssetWriterInput* m_videoInput = nil;
        AVAssetWriterInput* m_audioInput = nil;
        CMAudioFormatDescriptionRef m_audioFormat = nullptr;
        CVPixelBufferPoolRef m_pool = nullptr;

        std::thread m_thread;
        mutable std::mutex m_mutex;
        std::condition_variable m_cv;
        std::deque<RawFrame> m_raw;              // GL thread -> worker
        std::deque<CMSampleBufferRef> m_coded;   // VideoToolbox -> worker (+1 retained)
        std::deque<AudioItem> m_audio;           // GL thread -> worker
        bool m_finishRequested = false;
        bool m_cancelRequested = false;
        bool m_workerExited = false;  // guarded by m_mutex
        uint64_t m_events = 0;        // bumped on every push/output/request, guarded by m_mutex
        int64_t m_videoPushedFrame = -1;  // newest frame handed to pushVideo
        int64_t m_audioPushedEnd = 0;     // end sample of the newest pushAudio
        DoneFn m_doneFn;
        std::string m_error;

        std::atomic<bool> m_failed = false;
        std::atomic<bool> m_done = false;
        std::atomic<int64_t> m_videoCompleted = 0;

        // worker thread only
        int64_t m_submitted = 0;
        int64_t m_lastSubmittedFrame = -1;
        bool m_writerStarted = false;
        bool m_audioFinished = false;
        int64_t m_lastFrame = -1;
        int64_t m_audioNext = 0;  // next sample index the audio track expects
        bool m_warnedAudioStall = false;
    };

    bool AVEncoder::setup(std::string& error) {
        @autoreleasepool {
            auto const& c = m_config;
            if (c.width < 16 || c.height < 16 || (c.width % 2) || (c.height % 2)) {
                error = "Width and height must be even and at least 16";
                return false;
            }
            if (c.fps <= 0) {
                error = "Invalid FPS";
                return false;
            }

            // ---- writer (inputs can be added until startWriting)
            NSString* path = [NSString stringWithUTF8String:c.path.c_str()];
            NSURL* url = [NSURL fileURLWithPath:path];
            [[NSFileManager defaultManager] removeItemAtURL:url error:nil];

            NSError* err = nil;
            AVFileType fileType = c.container == Container::MOV ? AVFileTypeQuickTimeMovie : AVFileTypeMPEG4;
            m_writer = [[AVAssetWriter alloc] initWithURL:url fileType:fileType error:&err];
            if (!m_writer) {
                error = "Could not create the video file: " + describe(err);
                return false;
            }
            m_writer.shouldOptimizeForNetworkUse = NO;

            // ---- video encoder
            NSDictionary* bufferAttributes = @{
                (id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
                (id)kCVPixelBufferWidthKey: @(c.width),
                (id)kCVPixelBufferHeightKey: @(c.height),
                (id)kCVPixelBufferIOSurfacePropertiesKey: @{},
                (id)kCVPixelBufferOpenGLESCompatibilityKey: @YES,
            };

            CMVideoCodecType codecType = c.codec == VideoCodec::HEVC ? kCMVideoCodecType_HEVC : kCMVideoCodecType_H264;
            OSStatus st = VTCompressionSessionCreate(kCFAllocatorDefault, c.width, c.height, codecType, nullptr,
                                                     (__bridge CFDictionaryRef)bufferAttributes, nullptr,
                                                     &AVEncoder::compressionCallback, this, &m_session);
            if (st != noErr || !m_session) {
                m_session = nullptr;
                error = std::string("The ") + (c.codec == VideoCodec::HEVC ? "HEVC" : "H.264") +
                        " encoder is not available for " + std::to_string(c.width) + "x" + std::to_string(c.height) +
                        " on this device (" + std::to_string(st) + ")";
                return false;
            }

            long long bitrate = std::llround(std::clamp(c.bitrateMbps, 0.1, 1000.0) * 1'000'000.0);
            setProperty(m_session, kVTCompressionPropertyKey_RealTime, kCFBooleanFalse, m_log, "RealTime");
            // no B-frames (Silicate forces max_b_frames = 0 because YouTube dislikes them)
            setProperty(m_session, kVTCompressionPropertyKey_AllowFrameReordering, kCFBooleanFalse, m_log,
                        "AllowFrameReordering");
            setProperty(m_session, kVTCompressionPropertyKey_ProfileLevel,
                        c.codec == VideoCodec::HEVC ? kVTProfileLevel_HEVC_Main_AutoLevel
                                                    : kVTProfileLevel_H264_High_AutoLevel,
                        m_log, "ProfileLevel");
            setProperty(m_session, kVTCompressionPropertyKey_AverageBitRate, (__bridge CFTypeRef) @(bitrate), m_log,
                        "AverageBitRate");
            // cap peaks at 1.5x the average over one second
            NSArray* limits = @[@(bitrate * 3 / 2 / 8), @1];
            setProperty(m_session, kVTCompressionPropertyKey_DataRateLimits, (__bridge CFTypeRef)limits, m_log,
                        "DataRateLimits");
            setProperty(m_session, kVTCompressionPropertyKey_ExpectedFrameRate, (__bridge CFTypeRef) @(c.fps), m_log,
                        "ExpectedFrameRate");
            setProperty(m_session, kVTCompressionPropertyKey_MaxKeyFrameInterval,
                        (__bridge CFTypeRef) @(std::max(1, c.fps * 2)), m_log, "MaxKeyFrameInterval");
            // the renderer only has a few frames in flight: the encoder must not
            // sit on more of them than that waiting for look-ahead
            setProperty(m_session, kVTCompressionPropertyKey_MaxFrameDelayCount,
                        (__bridge CFTypeRef) @(std::max(0, c.maxFrameDelay)), m_log, "MaxFrameDelayCount");
            setProperty(m_session, kVTCompressionPropertyKey_ColorPrimaries, kCVImageBufferColorPrimaries_ITU_R_709_2,
                        m_log, "ColorPrimaries");
            setProperty(m_session, kVTCompressionPropertyKey_TransferFunction,
                        kCVImageBufferTransferFunction_ITU_R_709_2, m_log, "TransferFunction");
            setProperty(m_session, kVTCompressionPropertyKey_YCbCrMatrix, kCVImageBufferYCbCrMatrix_ITU_R_709_2, m_log,
                        "YCbCrMatrix");

            st = VTCompressionSessionPrepareToEncodeFrames(m_session);
            if (st != noErr) {
                error = "Could not prepare the video encoder (" + std::to_string(st) + ")";
                return false;
            }

            if (CVPixelBufferPoolRef pool = VTCompressionSessionGetPixelBufferPool(m_session)) {
                m_pool = CVPixelBufferPoolRetain(pool);
            } else {
                CVReturn cv = CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr,
                                                      (__bridge CFDictionaryRef)bufferAttributes, &m_pool);
                if (cv != kCVReturnSuccess || !m_pool) {
                    m_pool = nullptr;
                    error = "Could not create the pixel buffer pool (" + std::to_string(cv) + ")";
                    return false;
                }
            }

            // ---- audio (AVAssetWriter encodes the PCM to AAC, always stereo)
            if (c.audioSampleRate > 0) {
                AudioChannelLayout layout = {};
                layout.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
                NSData* layoutData = [NSData dataWithBytes:&layout length:sizeof(layout)];

                // AAC-LC limits measured with AudioConverter: 320k at 44.1/48 kHz,
                // 192k at 32 kHz, 128k below that
                int maxRate = c.audioSampleRate >= 44100 ? 320'000 : (c.audioSampleRate >= 32000 ? 192'000 : 128'000);
                int candidates[] = {std::min(c.audioBitrate, maxRate), 256'000, 192'000, 128'000, 96'000, 64'000};

                NSDictionary* audioSettings = nil;
                for (int br : candidates) {
                    if (br > maxRate || br <= 0) continue;
                    NSDictionary* s = @{
                        AVFormatIDKey: @(kAudioFormatMPEG4AAC),
                        AVSampleRateKey: @(c.audioSampleRate),
                        AVNumberOfChannelsKey: @2,
                        AVEncoderBitRateKey: @(br),
                        AVChannelLayoutKey: layoutData,
                    };
                    if ([m_writer canApplyOutputSettings:s forMediaType:AVMediaTypeAudio]) {
                        audioSettings = s;
                        break;
                    }
                }

                if (!audioSettings) {
                    this->log(kLogWarn, "[encoder] AAC encoder rejected " + std::to_string(c.audioSampleRate) +
                                            " Hz, recording without audio");
                } else {
                    AudioStreamBasicDescription asbd = {};
                    asbd.mSampleRate = c.audioSampleRate;
                    asbd.mFormatID = kAudioFormatLinearPCM;
                    asbd.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
                    asbd.mBytesPerPacket = 2 * sizeof(float);
                    asbd.mFramesPerPacket = 1;
                    asbd.mBytesPerFrame = 2 * sizeof(float);
                    asbd.mChannelsPerFrame = 2;
                    asbd.mBitsPerChannel = 32;

                    st = CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &asbd, sizeof(layout), &layout, 0,
                                                        nullptr, nullptr, &m_audioFormat);
                    if (st != noErr || !m_audioFormat) {
                        this->log(kLogWarn, "[encoder] CMAudioFormatDescriptionCreate failed (" + std::to_string(st) +
                                                "), recording without audio");
                        m_audioFormat = nullptr;
                    } else {
                        m_audioInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                                                          outputSettings:audioSettings];
                        m_audioInput.expectsMediaDataInRealTime = NO;
                        if ([m_writer canAddInput:m_audioInput]) {
                            [m_writer addInput:m_audioInput];
                            this->log(kLogInfo, "[encoder] audio: AAC " +
                                                    std::to_string([audioSettings[AVEncoderBitRateKey] intValue]) +
                                                    " bps @ " + std::to_string(c.audioSampleRate) + " Hz");
                        } else {
                            this->log(kLogWarn, "[encoder] could not add the audio track, recording without audio");
                            m_audioInput = nil;
                        }
                    }
                }
            }

            this->log(kLogInfo, std::string("[encoder] ") + (c.codec == VideoCodec::HEVC ? "HEVC " : "H.264 ") +
                                    std::to_string(c.width) + "x" + std::to_string(c.height) + " @ " +
                                    std::to_string(c.fps) + " fps, " + std::to_string(bitrate / 1000) +
                                    " kbps -> " + c.path);

            m_thread = std::thread([this] { this->threadMain(); });
            return true;
        }
    }

    void AVEncoder::compressionCallback(void* refcon, void*, OSStatus status, VTEncodeInfoFlags flags,
                                        CMSampleBufferRef sample) {
        auto* self = static_cast<AVEncoder*>(refcon);
        if (status != noErr) {
            self->fail("Video encoding failed (" + std::to_string(status) + ")");
        }
        {
            std::lock_guard lock(self->m_mutex);
            if (status == noErr && sample && !(flags & kVTEncodeInfo_FrameDropped)) {
                CFRetain(sample);
                self->m_coded.push_back(sample);
            }
            self->m_events++;
        }
        self->m_videoCompleted.fetch_add(1, std::memory_order_release);
        self->m_cv.notify_all();
    }

    void AVEncoder::fail(std::string message) {
        {
            std::lock_guard lock(m_mutex);
            if (m_error.empty()) m_error = std::move(message);
            m_events++;
        }
        if (!m_failed.exchange(true)) {
            this->log(kLogError, "[encoder] " + this->errorMessage());
        }
        m_cv.notify_all();
    }

    void AVEncoder::dropQueues() {
        std::deque<RawFrame> raw;
        std::deque<CMSampleBufferRef> coded;
        {
            std::lock_guard lock(m_mutex);
            raw.swap(m_raw);
            coded.swap(m_coded);
            m_audio.clear();
        }
        for (auto& item : raw) {
            if (item.buffer) CVPixelBufferRelease(item.buffer);
            m_videoCompleted.fetch_add(1, std::memory_order_release);
        }
        for (auto sample : coded) CFRelease(sample);
    }

    bool AVEncoder::startWriter(CMSampleBufferRef firstSample) {
        CMFormatDescriptionRef format = CMSampleBufferGetFormatDescription(firstSample);
        m_videoInput = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo
                                                          outputSettings:nil
                                                        sourceFormatHint:format];
        m_videoInput.expectsMediaDataInRealTime = NO;
        if (![m_writer canAddInput:m_videoInput]) {
            this->fail("Could not add the video track");
            return false;
        }
        [m_writer addInput:m_videoInput];

        if (![m_writer startWriting]) {
            this->fail("Could not start writing: " + describe(m_writer.error));
            return false;
        }
        [m_writer startSessionAtSourceTime:kCMTimeZero];
        m_writerStarted = true;
        return true;
    }

    bool AVEncoder::appendVideo(CMSampleBufferRef sample) {
        @autoreleasepool {
            CMTime pts = CMSampleBufferGetPresentationTimeStamp(sample);
            int64_t frame = CMTIME_IS_NUMERIC(pts) ? CMTimeConvertScale(pts, m_config.fps,
                                                                        kCMTimeRoundingMethod_RoundHalfAwayFromZero)
                                                         .value
                                                   : m_lastFrame + 1;
            bool ok = true;
            if (![m_videoInput appendSampleBuffer:sample]) {
                this->fail("Failed to append video: " + describe(m_writer.error));
                ok = false;
            } else {
                m_lastFrame = std::max(m_lastFrame, frame);
            }
            CFRelease(sample);
            return ok;
        }
    }

    bool AVEncoder::appendAudio(AudioItem& item) {
        @autoreleasepool {
            int64_t frames = static_cast<int64_t>(item.stereo.size() / 2);
            int64_t first = item.firstSample;

            // keep the audio timeline continuous: fill gaps with silence and
            // drop anything that overlaps what was already written
            if (first > m_audioNext) {
                if (!this->appendSilence(first - m_audioNext)) return false;
            }
            int64_t skip = std::max<int64_t>(0, m_audioNext - first);
            if (skip >= frames) return true;
            int64_t count = frames - skip;

            size_t bytes = static_cast<size_t>(count) * 2 * sizeof(float);
            CMBlockBufferRef block = nullptr;
            OSStatus st = CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, bytes, kCFAllocatorDefault,
                                                             nullptr, 0, bytes, kCMBlockBufferAssureMemoryNowFlag,
                                                             &block);
            if (st != kCMBlockBufferNoErr || !block) {
                this->fail("CMBlockBufferCreateWithMemoryBlock failed (" + std::to_string(st) + ")");
                return false;
            }
            st = CMBlockBufferReplaceDataBytes(item.stereo.data() + skip * 2, block, 0, bytes);
            if (st != kCMBlockBufferNoErr) {
                CFRelease(block);
                this->fail("CMBlockBufferReplaceDataBytes failed (" + std::to_string(st) + ")");
                return false;
            }

            CMSampleBufferRef sample = nullptr;
            st = CMAudioSampleBufferCreateReadyWithPacketDescriptions(
                kCFAllocatorDefault, block, m_audioFormat, static_cast<CMItemCount>(count),
                CMTimeMake(first + skip, m_config.audioSampleRate), nullptr, &sample);
            CFRelease(block);
            if (st != noErr || !sample) {
                this->fail("CMAudioSampleBufferCreateReadyWithPacketDescriptions failed (" + std::to_string(st) + ")");
                return false;
            }

            BOOL ok = [m_audioInput appendSampleBuffer:sample];
            CFRelease(sample);
            if (!ok) {
                this->fail("Failed to append audio: " + describe(m_writer.error));
                return false;
            }
            m_audioNext = first + frames;
            return true;
        }
    }

    bool AVEncoder::appendSilence(int64_t frames) {
        AudioItem silence;
        silence.firstSample = m_audioNext;
        silence.stereo.assign(static_cast<size_t>(frames) * 2, 0.f);
        return this->appendAudio(silence);
    }

    void AVEncoder::threadMain() {
        using clock = std::chrono::steady_clock;
        bool flushed = false;
        bool videoFinished = false;
        uint64_t seenEvents = ~0ull;
        auto lastInput = clock::now();
        auto stallSince = clock::time_point{};
        bool stalled = false;

        while (!m_failed) {
            @autoreleasepool {
                std::deque<RawFrame> raw;
                bool finishing = false;
                {
                    std::unique_lock lock(m_mutex);
                    // wake on news (pushes, encoder output, finish/cancel), and every
                    // 2 ms to recheck the writer inputs, which have no callbacks
                    m_cv.wait_for(lock, std::chrono::milliseconds(2), [&] {
                        return m_events != seenEvents || m_cancelRequested || m_failed;
                    });
                    seenEvents = m_events;
                    if (m_cancelRequested || m_failed) break;
                    raw.swap(m_raw);
                    finishing = m_finishRequested;
                }

                // 1. feed the video encoder; it never waits for the muxer
                for (auto& item : raw) {
                    if (m_failed) {
                        CVPixelBufferRelease(item.buffer);
                        item.buffer = nullptr;
                        m_videoCompleted.fetch_add(1, std::memory_order_release);
                        continue;
                    }
                    VTEncodeInfoFlags infoFlags = 0;
                    OSStatus st = VTCompressionSessionEncodeFrame(m_session, item.buffer,
                                                                  CMTimeMake(item.frame, m_config.fps),
                                                                  CMTimeMake(1, m_config.fps), nullptr, nullptr,
                                                                  &infoFlags);
                    CVPixelBufferRelease(item.buffer);  // VideoToolbox keeps its own reference
                    item.buffer = nullptr;
                    if (st != noErr) {
                        m_videoCompleted.fetch_add(1, std::memory_order_release);
                        this->fail("VTCompressionSessionEncodeFrame failed (" + std::to_string(st) + ")");
                        continue;
                    }
                    m_submitted++;
                    m_lastSubmittedFrame = item.frame;
                    lastInput = clock::now();
                }
                if (m_failed) break;

                // Safety net: if the encoder holds frames while no new input is
                // coming (the renderer is waiting for those very frames), make it
                // emit them instead of waiting for more look-ahead. Encoders that
                // honour MaxFrameDelayCount never get here; others (e.g. the
                // simulator's software H.264) would otherwise stall.
                if (!finishing && raw.empty() && m_lastSubmittedFrame >= 0) {
                    int64_t held = m_submitted - m_videoCompleted.load(std::memory_order_acquire);
                    auto idle = clock::now() - lastInput;
                    bool ringLikelyFull = held > m_config.maxFrameDelay && idle > std::chrono::milliseconds(4);
                    bool idleTooLong = held > 0 && idle > std::chrono::milliseconds(150);
                    if (ringLikelyFull || idleTooLong) {
                        VTCompressionSessionCompleteFrames(m_session,
                                                           CMTimeMake(m_lastSubmittedFrame, m_config.fps));
                        lastInput = clock::now();
                    }
                }

                if (finishing && !flushed) {
                    bool rawEmpty;
                    {
                        std::lock_guard lock(m_mutex);
                        rawEmpty = m_raw.empty();
                    }
                    if (rawEmpty) {
                        // emits every pending frame through the callback
                        VTCompressionSessionCompleteFrames(m_session, kCMTimeInvalid);
                        flushed = true;
                    }
                }

                // 2. interleave compressed video and audio into the file
                bool progressed = true;
                while (progressed && !m_failed) {
                    progressed = false;
                    CMSampleBufferRef video = nullptr;
                    AudioItem audio;
                    bool haveAudio = false;
                    {
                        std::lock_guard lock(m_mutex);
                        if (m_cancelRequested) break;
                        if (!m_writerStarted && m_coded.empty()) break;

                        if (m_writerStarted) {
                            double inf = std::numeric_limits<double>::infinity();
                            double tv = m_coded.empty() ? inf
                                                        : CMTimeGetSeconds(
                                                              CMSampleBufferGetPresentationTimeStamp(m_coded.front()));
                            double ta = m_audio.empty() ? inf
                                                        : static_cast<double>(m_audio.front().firstSample) /
                                                              m_config.audioSampleRate;
                            bool videoReady = !m_coded.empty() && m_videoInput.readyForMoreMediaData;
                            bool audioReady = !m_audio.empty() && m_audioInput && !m_audioFinished &&
                                              m_audioInput.readyForMoreMediaData;

                            bool preferVideo = tv <= ta;
                            bool takeVideo = false, takeAudio = false;
                            if (preferVideo ? videoReady : audioReady) {
                                (preferVideo ? takeVideo : takeAudio) = true;
                            } else if (preferVideo ? audioReady : videoReady) {
                                (preferVideo ? takeAudio : takeVideo) = true;
                            }

                            if (takeVideo) {
                                video = m_coded.front();
                                m_coded.pop_front();
                            } else if (takeAudio) {
                                audio = std::move(m_audio.front());
                                m_audio.pop_front();
                                haveAudio = true;
                            }

                            // Audio normally leads the picture, and AVAssetWriter may
                            // legitimately wait for it for a long time on a slow render.
                            // Only if the producer itself stopped delivering audio (it
                            // lags the pushed video by more than a second) pad with
                            // silence so the file can still be written.
                            double pushedVideoTime = static_cast<double>(m_videoPushedFrame + 1) / m_config.fps;
                            double pushedAudioTime =
                                static_cast<double>(m_audioPushedEnd) / m_config.audioSampleRate;
                            bool audioMissing = !video && !haveAudio && !m_coded.empty() && m_audio.empty() &&
                                                m_audioInput && !m_audioFinished &&
                                                !m_videoInput.readyForMoreMediaData &&
                                                m_audioInput.readyForMoreMediaData &&
                                                pushedVideoTime - pushedAudioTime > 1.0;
                            if (audioMissing) {
                                if (!stalled) {
                                    stalled = true;
                                    stallSince = clock::now();
                                }
                            } else {
                                stalled = false;
                            }
                        }
                    }

                    if (!m_writerStarted) {
                        CMSampleBufferRef first = nullptr;
                        {
                            std::lock_guard lock(m_mutex);
                            if (!m_coded.empty()) first = m_coded.front();
                        }
                        if (first && this->startWriter(first)) progressed = true;
                        continue;
                    }

                    if (video) {
                        if (!this->appendVideo(video)) break;
                        progressed = true;
                    } else if (haveAudio) {
                        if (!this->appendAudio(audio)) break;
                        progressed = true;
                    } else if (stalled && clock::now() - stallSince > std::chrono::milliseconds(200)) {
                        int64_t target;
                        {
                            std::lock_guard lock(m_mutex);
                            // cover everything the producer has pushed so far, plus slack
                            target = ((m_videoPushedFrame + 1) * m_config.audioSampleRate) / m_config.fps +
                                     m_config.audioSampleRate / 2;
                        }
                        if (target > m_audioNext) {
                            if (!m_warnedAudioStall) {
                                m_warnedAudioStall = true;
                                this->log(kLogWarn, "[encoder] audio is not arriving, padding it with silence");
                            }
                            if (!this->appendSilence(target - m_audioNext)) break;
                            progressed = true;
                        }
                        stalled = false;
                    }
                }
                if (m_failed) break;

                if (m_writerStarted && m_writer.status == AVAssetWriterStatusFailed) {
                    this->fail("Writer failed: " + describe(m_writer.error));
                    break;
                }

                // 3. finishing: everything the encoder will ever emit is in the
                // queues once it has been flushed
                if (finishing && flushed) {
                    bool videoQueuesEmpty, audioEmpty;
                    {
                        std::lock_guard lock(m_mutex);
                        videoQueuesEmpty = m_raw.empty() && m_coded.empty();
                        audioEmpty = m_audio.empty();
                    }
                    if (videoQueuesEmpty) {
                        // no video was produced at all: there is no file to write
                        if (!m_writerStarted) break;

                        if (!videoFinished) {
                            // no more video is coming: don't let the writer hold the
                            // remaining audio back to interleave it with video
                            [m_videoInput markAsFinished];
                            videoFinished = true;
                        }
                        if (!m_audioInput || m_audioFinished) break;

                        if (audioEmpty) {
                            // the audio track should last as long as the picture
                            int64_t videoEnd = ((m_lastFrame + 1) * m_config.audioSampleRate) / m_config.fps;
                            if (m_audioNext < videoEnd) {
                                if (m_audioInput.readyForMoreMediaData &&
                                    !this->appendSilence(videoEnd - m_audioNext)) {
                                    break;
                                }
                            } else {
                                [m_audioInput markAsFinished];
                                m_audioFinished = true;
                                break;
                            }
                        }
                        // otherwise the interleave loop writes the remaining audio
                    }
                }
            }
        }

        bool cancelled;
        DoneFn done;
        {
            std::lock_guard lock(m_mutex);
            cancelled = m_cancelRequested;
            done = std::move(m_doneFn);
        }
        if (m_session && (cancelled || m_failed)) {
            VTCompressionSessionCompleteFrames(m_session, kCMTimeInvalid);
        }
        this->dropQueues();

        bool ok = false;
        std::string error;
        @autoreleasepool {
            NSURL* url = m_writer.outputURL;
            if (cancelled || m_failed || m_lastFrame < 0) {
                if (m_writer.status == AVAssetWriterStatusWriting) [m_writer cancelWriting];
                if (url) [[NSFileManager defaultManager] removeItemAtURL:url error:nil];
                error = cancelled ? "Render cancelled" : (m_failed ? this->errorMessage() : "No frames were recorded");
            } else {
                if (!videoFinished) [m_videoInput markAsFinished];
                if (m_audioInput && !m_audioFinished) [m_audioInput markAsFinished];
                [m_writer endSessionAtSourceTime:CMTimeMake(m_lastFrame + 1, m_config.fps)];

                dispatch_semaphore_t sema = dispatch_semaphore_create(0);
                [m_writer finishWritingWithCompletionHandler:^{
                    dispatch_semaphore_signal(sema);
                }];
                dispatch_semaphore_wait(sema, DISPATCH_TIME_FOREVER);

                if (m_writer.status == AVAssetWriterStatusCompleted) {
                    ok = true;
                    this->log(kLogInfo, "[encoder] finished: " + std::to_string(m_lastFrame + 1) + " frames");
                } else {
                    error = "Could not finish the video: " + describe(m_writer.error);
                    this->log(kLogError, "[encoder] " + error);
                }
            }
        }

        {
            std::lock_guard lock(m_mutex);
            m_workerExited = true;
            // finish() may have been called while the file was being closed
            if (!done) done = std::move(m_doneFn);
        }
        m_done = true;
        if (done) done(ok, error);
    }

    std::unique_ptr<VideoEncoder> VideoEncoder::create(EncoderConfig const& config, LogFn log, std::string& error) {
        auto encoder = std::make_unique<AVEncoder>(config, std::move(log));
        if (!encoder->setup(error)) {
            return nullptr;
        }
        return encoder;
    }
}
