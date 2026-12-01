// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Port of Silicate's Renderer (render/renderer.hpp/.cpp). The control flow is
// kept: queueStart / startIfQueued / start, acquireView / restoreView /
// withOriginalView, tryBeginFrame / update / capture / displayPreview,
// signalStop / finishStop / stop. What changed for iOS:
//  * FFmpeg (avcodec/avformat/swresample) -> AVAssetWriter (VideoEncoder)
//  * desktop GL PBO readback -> IOSurface pixel buffers (RenderTexture)
//  * everything bot specific (replay queue, lock delta, layout mode, ImGui UI)
//    is gone, so the renderer records whatever plays: you or any bot's macro.
#pragma once

#include <Geode/Geode.hpp>
#include <asp/fs.hpp>

#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

#include "encoder.hpp"
#include "texture.hpp"

namespace quartz {
    // Silicate's RendererSettings + the renderer-related SLSettings, read
    // from the Geode mod settings when a render starts.
    struct RenderSettings {
        int width = 1920;
        int height = 1080;
        int fps = 60;
        double bitrateMbps = 30.0;
        VideoCodec codec = VideoCodec::H264;
        Container container = Container::MP4;

        double musicVolume = 1.0;
        double sfxVolume = 1.0;
        bool audioPreview = false;

        double fadeIn = 1.5;
        double fadeOut = 1.5;
        double afterEnd = 5.0;
        bool stopOnComplete = true;
        bool recordBeforeStart = false;  // Silicate's "record_paused" / m_firstAttemptPause

        bool autoVideoName = true;
        std::string videoNameTemplate = "%name%_%rand%";
        std::string videoName = "output";
        bool autoExitLevel = false;
        bool shareWhenDone = true;
        bool showPreview = true;
        bool lockDelta = true;

        static RenderSettings load();
        // Silicate's GUARD(...) checks from Renderer::start()
        geode::Result<> validate() const;
        char const* extension() const { return container == Container::MOV ? "mov" : "mp4"; }
    };

    // Every piece of cocos/GD state that laying the game out for a window size
    // touches (CCEGLViewProtocol::setFrameSize, CCDirector::updateScreenScale,
    // setDesignResolutionSize). Captured once and written back exactly.
    struct ScreenState {
        cocos2d::CCSize screenSize;
        cocos2d::CCSize designSize;
        cocos2d::CCRect viewPortRect;
        float scaleX = 1.f;
        float scaleY = 1.f;
        ResolutionPolicy policy = kResolutionUnKnown;

        cocos2d::CCSize winSizeInPoints;
        float contentScaleFactor = 1.f;
        cocos2d::CCSize scaleFactorBase;
        cocos2d::CCSize resolutionInPixels;
        cocos2d::ccDirectorProjection projection = cocos2d::kCCDirectorProjection2D;
        float screenScaleFactor = 1.f;
        float screenScaleFactorMax = 1.f;
        float screenScaleFactorW = 1.f;
        float screenScaleFactorH = 1.f;
        float screenTop = 0.f;
        float screenBottom = 0.f;
        float screenLeft = 0.f;
        float screenRight = 0.f;
        bool valid = false;

        static ScreenState capture();
        void apply() const;
        std::string describe() const;
    };

    struct ShaderLayerBackup {
        ShaderLayer* layer = nullptr;  // identity only, never dereferenced unless current
        geode::Ref<cocos2d::CCRenderTexture> texture;
        cocos2d::CCSize screenSize;
        float scaleFactor = 1.f;
        float aspectRatio = 1.f;
        cocos2d::CCSize textureContentSize;
        cocos2d::CCSize targetTextureSize;
        cocos2d::CCSize targetTextureSizeExtra;
        cocos2d::CCRect spriteRect;
        float textureScaleX = 1.f;
        float textureScaleY = 1.f;
    };

    class Renderer {
       public:
        static Renderer* get() {
            static Renderer instance;
            return &instance;
        }

        // ---- lifecycle (Silicate names)
        void queueStart() { m_shouldStart = true; }
        void cancelQueuedStart() { m_shouldStart = false; }
        bool isQueued() const { return m_shouldStart; }
        // Called before PlayLayer::init when a render is queued, so the level
        // is laid out for the output aspect ratio from the start.
        void prepareQueued();
        void startIfQueued();
        geode::Result<> start();
        void signalStop();
        // Called at the top of every CCDirector::drawScene: finalises a render
        // whose encoder has finished.
        void finishStop();

        bool isRecording() const { return m_recording; }
        bool isFinishing() const { return m_encoder != nullptr && !m_recording; }
        bool isBusy() const { return m_recording || m_encoder != nullptr; }

        // ---- view handling (Silicate)
        void acquireView();
        void restoreView();
        void withOriginalView(std::function<void()> const& callback);
        bool isViewAcquired() const { return m_viewResized; }
        // visible size (in points) of the game's own layout on this screen
        cocos2d::CCSize originalViewSize() const { return m_originalScreen.winSizeInPoints; }
        cocos2d::CCSize renderViewSize() const { return m_renderScreen.winSizeInPoints; }

        // FMOD is switched to non-realtime mixing on the first frame that is
        // actually recorded, not when the render is armed: until the level has
        // started GD still needs its normal audio updates (it waits for the
        // music before the attempt begins).
        void ensureAudioAttached();

        // ---- per frame (called from the CCDirector::drawScene hook)
        void beginDrawScene();
        bool tryBeginFrame();
        void update(PlayLayer* pl);
        void displayPreview();
        float getDt() const { return 1.0f / static_cast<float>(m_settings.fps); }
        double getDtExact() const { return 1.0 / static_cast<double>(m_settings.fps); }
        bool inRenderStep() const { return m_inRenderStep; }
        void setInRenderStep(bool value) { m_inRenderStep = value; }
        bool shouldRecordFrame(PlayLayer* pl) const;

        // ---- status
        RenderSettings const& settings() const { return m_settings; }
        int64_t framesCaptured() const { return m_updateIndex; }
        double recordedSeconds() const { return m_time; }
        asp::fs::Path const& lastVideo() const { return m_lastVideo; }
        asp::fs::Path videosDir() const;

        bool m_shouldQuit = false;

       private:
        Renderer() = default;

        void stop(bool ok, std::string const& error);
        void abortStart();
        void capture();
        void harvestCompleted();
        void flushPending();
        void pushAudio();
        void drawOverlay();
        void onEncoderDone(bool ok, std::string const& error);
        void resizeShaderLayer(cocos2d::CCSize size);
        void restoreShaderLayer();

        RenderSettings m_settings;
        RenderTexture m_texture;
        std::unique_ptr<VideoEncoder> m_encoder;

        bool m_shouldStart = false;
        std::atomic<bool> m_recording = false;
        bool m_inRenderStep = false;
        bool m_audioEnabled = false;
        bool m_audioPending = false;
        int m_sampleRate = 0;

        // Silicate's counters
        int64_t m_updateIndex = 0;
        int m_seenFrames = 0;
        double m_time = 0.0;
        double m_endTime = 0.0;
        float m_fadeThreshold = 1.0f;
        std::deque<int64_t> m_ptsQueue;
        int m_failedIssues = 0;

        // encoder completion (set on the encode thread)
        std::atomic<bool> m_encoderDone = false;
        bool m_encoderOk = false;
        std::string m_encoderError;
        std::mutex m_doneMutex;

        // view state
        bool m_viewResized = false;
        bool m_levelBuiltForRender = false;
        bool m_loggedScreens = false;
        ScreenState m_originalScreen;
        ScreenState m_renderScreen;
        ShaderLayerBackup m_shaderBackup;
        GLint m_screenFbo = 0;
        int m_screenWidth = 0;
        int m_screenHeight = 0;

        asp::fs::Path m_outputPath;
        asp::fs::Path m_lastVideo;

        geode::Ref<cocos2d::CCLabelBMFont> m_overlay;
        int m_overlayCounter = 0;
    };
}
