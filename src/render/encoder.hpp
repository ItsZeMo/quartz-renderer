// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Replacement for the FFmpeg half of Silicate's Renderer (start / encode /
// write / writeAudio / stop / recordLoop) built on AVAssetWriter, which drives
// the iOS hardware H.264 / HEVC encoder and the AAC encoder.
//
// Plain C++ interface (no Objective-C types) so the rest of the mod stays C++.
// No Geode dependency: also used by the simulator test harness.
#pragma once

#include <CoreVideo/CoreVideo.h>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace quartz {
    enum class VideoCodec { H264, HEVC };
    enum class Container { MP4, MOV };

    struct EncoderConfig {
        std::string path;
        int width = 1920;
        int height = 1080;
        int fps = 60;
        double bitrateMbps = 30.0;
        VideoCodec codec = VideoCodec::H264;
        Container container = Container::MP4;

        // 0 disables the audio track
        int audioSampleRate = 0;
        // channels of the PCM passed to pushAudio(); the file is always stereo
        int audioInputChannels = 2;
        int audioBitrate = 256'000;

        // frames VideoToolbox may hold before it must emit one; has to be
        // smaller than the capture ring or the renderer would wait forever
        int maxFrameDelay = 3;
    };

    class VideoEncoder {
       public:
        using LogFn = std::function<void(int level, std::string const& message)>;
        using DoneFn = std::function<void(bool ok, std::string const& error)>;

        // Creates the writer, starts the session at t = 0 and spawns the
        // encode thread. Returns nullptr and fills `error` on failure.
        static std::unique_ptr<VideoEncoder> create(EncoderConfig const& config, LogFn log, std::string& error);

        virtual ~VideoEncoder() = default;

        // Pool producing BGRA, IOSurface-backed, OpenGL ES compatible buffers
        // of exactly width x height.
        virtual CVPixelBufferPoolRef pixelBufferPool() const = 0;

        // Takes ownership of a +1 retained pixel buffer. Its presentation time
        // is frameIndex / fps.
        virtual void pushVideo(CVPixelBufferRef buffer, int64_t frameIndex) = 0;

        // Copies `frames` interleaved float frames (audioInputChannels wide,
        // down-mixed to stereo). Their presentation time is firstSample / rate.
        virtual void pushAudio(float const* interleaved, size_t frames, int64_t firstSample) = 0;

        // Number of video frames handed to AVAssetWriter so far.
        virtual int64_t videoFramesWritten() const = 0;

        virtual bool hasFailed() const = 0;
        virtual std::string errorMessage() const = 0;

        // Stops accepting input, writes everything still queued, finishes the
        // file and then calls done() from the encode thread.
        virtual void finish(DoneFn done) = 0;

        // Aborts: drops queued data, cancels writing and deletes the file.
        virtual void cancel() = 0;

        virtual bool isDone() const = 0;
    };
}
