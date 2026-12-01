// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "renderer.hpp"

#include <Geode/Geode.hpp>
#include <Geode/ui/Notification.hpp>

#include <algorithm>
#include <cmath>

#include "../platform/ios.hpp"
#include "dsp.hpp"
#include "naming.hpp"

using namespace geode::prelude;

namespace quartz {
    // ------------------------------------------------------------------
    // settings

    RenderSettings RenderSettings::load() {
        auto mod = Mod::get();
        RenderSettings s;
        s.width = static_cast<int>(mod->getSettingValue<int64_t>("width"));
        s.height = static_cast<int>(mod->getSettingValue<int64_t>("height"));
        s.fps = static_cast<int>(mod->getSettingValue<int64_t>("fps"));
        s.bitrateMbps = mod->getSettingValue<double>("bitrate");
        s.codec = mod->getSettingValue<std::string>("codec") == "HEVC" ? VideoCodec::HEVC : VideoCodec::H264;
        s.container = mod->getSettingValue<std::string>("container") == "mov" ? Container::MOV : Container::MP4;

        s.musicVolume = mod->getSettingValue<double>("music-volume");
        s.sfxVolume = mod->getSettingValue<double>("sfx-volume");
        s.audioPreview = mod->getSettingValue<bool>("audio-preview");

        s.fadeIn = mod->getSettingValue<double>("fade-in");
        s.fadeOut = mod->getSettingValue<double>("fade-out");
        s.afterEnd = mod->getSettingValue<double>("after-end");
        s.stopOnComplete = mod->getSettingValue<bool>("stop-on-complete");
        s.recordBeforeStart = mod->getSettingValue<bool>("record-before-start");

        s.autoVideoName = mod->getSettingValue<bool>("auto-video-name");
        s.videoNameTemplate = mod->getSettingValue<std::string>("video-name-template");
        s.videoName = mod->getSettingValue<std::string>("video-name");
        s.autoExitLevel = mod->getSettingValue<bool>("auto-exit-level");
        s.shareWhenDone = mod->getSettingValue<bool>("share-when-done");
        s.showPreview = mod->getSettingValue<bool>("show-preview");
        s.lockDelta = mod->getSettingValue<bool>("lock-delta");

        // 4:2:0 video needs even dimensions
        s.width &= ~1;
        s.height &= ~1;
        return s;
    }

    geode::Result<> RenderSettings::validate() const {
#define QUARTZ_GUARD(expr, msg) \
    if (expr) return geode::Err(msg);

        QUARTZ_GUARD(width < 16 || height < 16, "Width and height must be at least 16");
        QUARTZ_GUARD(width > 8192 || height > 8192, "Width or height too large (max is 8192)");
        QUARTZ_GUARD(fps <= 0, "Invalid render FPS");
        QUARTZ_GUARD(!(bitrateMbps > 0) || !std::isfinite(bitrateMbps), "Invalid bitrate");
        QUARTZ_GUARD(fadeIn < 0 || fadeOut < 0, "Fade times must be non-negative");
        QUARTZ_GUARD(afterEnd < 0, "After end time must be non-negative");
        QUARTZ_GUARD(fadeOut > afterEnd, "Fade out time must be less than or equal to after end time");
        QUARTZ_GUARD(!autoVideoName && videoName.empty(), "Video name must not be empty");

#undef QUARTZ_GUARD
        return geode::Ok();
    }

    // ------------------------------------------------------------------
    // view handling (Silicate's silentChangeSize / resizeShaderLayer)

    // Lays cocos out for a window of `size` pixels without touching the real
    // EAGLView, the way GD/Geode do when a window or surface is resized
    // (Silicate's silentChangeSize; Geode's Android loader does the same).
    static void silentChangeSize(CCSize size) {
        auto director = CCDirector::sharedDirector();
        auto view = director->getOpenGLView();
        view->CCEGLViewProtocol::setFrameSize(size.width, size.height);
        director->updateScreenScale(size);
        director->setViewport();
        director->setProjection(kCCDirectorProjection2D);
        glViewport(0, 0, static_cast<GLsizei>(size.width), static_cast<GLsizei>(size.height));
    }

    // GD's screen-scale members are protected; reach them through a derived
    // class (pointer to member formed in the derived class' scope).
    struct DirectorAccess : CCDirector {
        static constexpr float CCDirector::*screenScaleFactor() { return &DirectorAccess::m_fScreenScaleFactor; }
        static constexpr float CCDirector::*screenScaleFactorMax() { return &DirectorAccess::m_fScreenScaleFactorMax; }
        static constexpr float CCDirector::*screenScaleFactorW() { return &DirectorAccess::m_fScreenScaleFactorW; }
        static constexpr float CCDirector::*screenScaleFactorH() { return &DirectorAccess::m_fScreenScaleFactorH; }
        static constexpr float CCDirector::*screenTop() { return &DirectorAccess::m_fScreenTop; }
        static constexpr float CCDirector::*screenBottom() { return &DirectorAccess::m_fScreenBottom; }
        static constexpr float CCDirector::*screenLeft() { return &DirectorAccess::m_fScreenLeft; }
        static constexpr float CCDirector::*screenRight() { return &DirectorAccess::m_fScreenRight; }
    };

    ScreenState ScreenState::capture() {
        ScreenState s;
        auto director = CCDirector::sharedDirector();
        auto view = director ? director->getOpenGLView() : nullptr;
        if (!view) return s;

        s.screenSize = view->m_obScreenSize;
        s.designSize = view->m_obDesignResolutionSize;
        s.viewPortRect = view->m_obViewPortRect;
        s.scaleX = view->m_fScaleX;
        s.scaleY = view->m_fScaleY;
        s.policy = view->m_eResolutionPolicy;

        s.winSizeInPoints = director->m_obWinSizeInPoints;
        s.contentScaleFactor = director->m_fContentScaleFactor;
        s.scaleFactorBase = director->m_obScaleFactor;
        s.resolutionInPixels = director->m_obResolutionInPixels;
        s.projection = director->m_eProjection;
        s.screenScaleFactor = director->*DirectorAccess::screenScaleFactor();
        s.screenScaleFactorMax = director->*DirectorAccess::screenScaleFactorMax();
        s.screenScaleFactorW = director->*DirectorAccess::screenScaleFactorW();
        s.screenScaleFactorH = director->*DirectorAccess::screenScaleFactorH();
        s.screenTop = director->*DirectorAccess::screenTop();
        s.screenBottom = director->*DirectorAccess::screenBottom();
        s.screenLeft = director->*DirectorAccess::screenLeft();
        s.screenRight = director->*DirectorAccess::screenRight();
        s.valid = true;
        return s;
    }

    void ScreenState::apply() const {
        if (!valid) return;
        auto director = CCDirector::sharedDirector();
        auto view = director ? director->getOpenGLView() : nullptr;
        if (!view) return;

        view->m_obScreenSize = screenSize;
        view->m_obDesignResolutionSize = designSize;
        view->m_obViewPortRect = viewPortRect;
        view->m_fScaleX = scaleX;
        view->m_fScaleY = scaleY;
        view->m_eResolutionPolicy = policy;

        director->m_obWinSizeInPoints = winSizeInPoints;
        director->m_fContentScaleFactor = contentScaleFactor;
        director->m_obScaleFactor = scaleFactorBase;
        director->m_obResolutionInPixels = resolutionInPixels;
        director->*DirectorAccess::screenScaleFactor() = screenScaleFactor;
        director->*DirectorAccess::screenScaleFactorMax() = screenScaleFactorMax;
        director->*DirectorAccess::screenScaleFactorW() = screenScaleFactorW;
        director->*DirectorAccess::screenScaleFactorH() = screenScaleFactorH;
        director->*DirectorAccess::screenTop() = screenTop;
        director->*DirectorAccess::screenBottom() = screenBottom;
        director->*DirectorAccess::screenLeft() = screenLeft;
        director->*DirectorAccess::screenRight() = screenRight;

        director->setViewport();
        director->setProjection(projection);
    }

    std::string ScreenState::describe() const {
        return fmt::format(
            "frame {}x{} design {}x{} scale {:.4f}/{:.4f} viewport ({},{} {}x{}) policy {} | win {}x{} csf {} "
            "screenScale {:.4f} (max {:.4f}, w {:.4f}, h {:.4f}) edges t{} b{} l{} r{} base {}x{} px {}x{}",
            screenSize.width, screenSize.height, designSize.width, designSize.height, scaleX, scaleY,
            viewPortRect.origin.x, viewPortRect.origin.y, viewPortRect.size.width, viewPortRect.size.height,
            static_cast<int>(policy), winSizeInPoints.width, winSizeInPoints.height, contentScaleFactor,
            screenScaleFactor, screenScaleFactorMax, screenScaleFactorW, screenScaleFactorH, screenTop, screenBottom,
            screenLeft, screenRight, scaleFactorBase.width, scaleFactorBase.height, resolutionInPixels.width,
            resolutionInPixels.height);
    }

    // GD's shader layer renders into its own screen-sized render texture;
    // give it the output resolution so shader triggers render at full quality
    // (Silicate's resizeShaderLayer). The layer's original texture and fields
    // are kept so they can be put back exactly.
    void Renderer::resizeShaderLayer(CCSize size) {
        auto gjbgl = GJBaseGameLayer::get();
        if (!gjbgl || !gjbgl->m_shaderLayer) return;

        ShaderLayer* sh = gjbgl->m_shaderLayer;
        if (m_shaderBackup.layer != sh) {
            m_shaderBackup = ShaderLayerBackup{};
            m_shaderBackup.layer = sh;
            m_shaderBackup.texture = sh->m_renderTexture;
            m_shaderBackup.screenSize = sh->m_screenSize;
            m_shaderBackup.scaleFactor = sh->m_scaleFactor;
            m_shaderBackup.aspectRatio = sh->m_aspectRatio;
            m_shaderBackup.textureContentSize = sh->m_textureContentSize;
            m_shaderBackup.targetTextureSize = sh->m_targetTextureSize;
            m_shaderBackup.targetTextureSizeExtra = sh->m_targetTextureSizeExtra;
            m_shaderBackup.spriteRect = sh->m_sprite ? sh->m_sprite->getTextureRect() : CCRect();
            m_shaderBackup.textureScaleX = sh->m_state.m_textureScaleX;
            m_shaderBackup.textureScaleY = sh->m_state.m_textureScaleY;
        }

        auto winSize = CCDirector::get()->getWinSize();
        sh->m_screenSize = size;
        sh->m_scaleFactor = size.height / winSize.height;
        sh->m_aspectRatio = size.width / size.height;

        float csf = CCDirector::get()->getContentScaleFactor();
        CCDirector::get()->setContentScaleFactor(1.0f);
        auto texture = CCRenderTexture::create(static_cast<int>(size.width), static_cast<int>(size.height),
                                               kCCTexture2DPixelFormat_RGBA8888);
        CCDirector::get()->setContentScaleFactor(csf);
        if (!texture) {
            log::error("Failed to recreate the shader layer render texture at {}x{}", size.width, size.height);
            return;
        }

        if (sh->m_renderTexture) sh->m_renderTexture->release();
        sh->m_renderTexture = texture;
        sh->m_renderTexture->retain();

        sh->m_sprite->setTexture(sh->m_renderTexture->getSprite()->getTexture());
        sh->m_textureContentSize = sh->m_sprite->getTexture()->getContentSize();
        sh->m_targetTextureSize = size;
        sh->m_targetTextureSizeExtra = CCSize(0.0f, 0.0f);
        sh->m_sprite->setTextureRect({-1.0f, -1.0f, size.width + 2.0f, size.height + 2.0f});
        sh->m_state.m_textureScaleX = size.width / winSize.width;
        sh->m_state.m_textureScaleY = size.height / winSize.height;
    }

    void Renderer::restoreShaderLayer() {
        auto gjbgl = GJBaseGameLayer::get();
        ShaderLayer* sh = gjbgl ? gjbgl->m_shaderLayer : nullptr;

        if (sh && sh == m_shaderBackup.layer && m_shaderBackup.texture && !m_levelBuiltForRender) {
            // put GD's own texture and numbers back
            if (sh->m_renderTexture != m_shaderBackup.texture) {
                if (sh->m_renderTexture) sh->m_renderTexture->release();
                sh->m_renderTexture = m_shaderBackup.texture;
                sh->m_renderTexture->retain();
            }
            sh->m_screenSize = m_shaderBackup.screenSize;
            sh->m_scaleFactor = m_shaderBackup.scaleFactor;
            sh->m_aspectRatio = m_shaderBackup.aspectRatio;
            sh->m_textureContentSize = m_shaderBackup.textureContentSize;
            sh->m_targetTextureSize = m_shaderBackup.targetTextureSize;
            sh->m_targetTextureSizeExtra = m_shaderBackup.targetTextureSizeExtra;
            sh->m_state.m_textureScaleX = m_shaderBackup.textureScaleX;
            sh->m_state.m_textureScaleY = m_shaderBackup.textureScaleY;
            if (sh->m_sprite) {
                sh->m_sprite->setTexture(sh->m_renderTexture->getSprite()->getTexture());
                sh->m_sprite->setTextureRect(m_shaderBackup.spriteRect);
            }
        } else if (sh && m_originalScreen.valid) {
            // the level was built for the render resolution (queued render):
            // there is no screen-sized original, size it for the screen
            this->resizeShaderLayer(m_originalScreen.screenSize);
        }
        m_shaderBackup = ShaderLayerBackup{};
    }

    static bool queryFramebufferSize(GLint fbo, int& width, int& height) {
        GLint previousFbo = 0, previousRb = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &previousFbo);
        glGetIntegerv(GL_RENDERBUFFER_BINDING, &previousRb);

        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo));
        GLint type = GL_NONE, name = 0;
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              GL_FRAMEBUFFER_ATTACHMENT_OBJECT_TYPE, &type);
        glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0,
                                              GL_FRAMEBUFFER_ATTACHMENT_OBJECT_NAME, &name);
        bool ok = false;
        if (type == GL_RENDERBUFFER && name) {
            GLint w = 0, h = 0;
            glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(name));
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_WIDTH, &w);
            glGetRenderbufferParameteriv(GL_RENDERBUFFER, GL_RENDERBUFFER_HEIGHT, &h);
            if (w > 0 && h > 0) {
                width = w;
                height = h;
                ok = true;
            }
        }

        glBindRenderbuffer(GL_RENDERBUFFER, static_cast<GLuint>(previousRb));
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(previousFbo));
        return ok;
    }

    // Silicate re-ran silentChangeSize every frame and "restored" with it too.
    // On iOS GD sets the screen up differently at launch (setupScreenScale is
    // a different, much shorter function there), so recomputing the original
    // size through updateScreenScale left the game zoomed in. Both layouts are
    // now captured once and written back exactly.
    void Renderer::acquireView() {
        CCSize renderSize(static_cast<float>(m_settings.width), static_cast<float>(m_settings.height));

        if (m_viewResized) {
            m_renderScreen.apply();

            auto gjbgl = GJBaseGameLayer::get();
            if (m_recording && gjbgl && gjbgl->m_shaderLayer) {
                auto shaderLayer = gjbgl->m_shaderLayer;
                if (!shaderLayer->m_screenSize.equals(renderSize) ||
                    !shaderLayer->m_targetTextureSize.equals(renderSize)) {
                    this->resizeShaderLayer(renderSize);
                }
            }
            return;
        }

        m_originalScreen = ScreenState::capture();
        // a queued render acquires the view before PlayLayer::init: the level
        // is then built for the render resolution
        m_levelBuiltForRender = GJBaseGameLayer::get() == nullptr;
        silentChangeSize(renderSize);
        m_renderScreen = ScreenState::capture();
        m_viewResized = true;

        if (!m_loggedScreens) {
            m_loggedScreens = true;
            log::info("[view] screen: {}", m_originalScreen.describe());
            log::info("[view] render: {}", m_renderScreen.describe());
        }

        if (m_recording) this->resizeShaderLayer(renderSize);
    }

    void Renderer::restoreView() {
        if (!m_viewResized) return;

        m_viewResized = false;
        m_originalScreen.apply();
        this->restoreShaderLayer();
    }

    void Renderer::withOriginalView(std::function<void()> const& callback) {
        if (!m_viewResized) {
            callback();
            return;
        }

        m_originalScreen.apply();
        callback();
        // the callback may have restored the view for good (e.g. a touch that
        // paused the game); only go back to the render layout if it did not
        if (m_viewResized) {
            m_renderScreen.apply();
        }
    }

    asp::fs::Path Renderer::videosDir() const { return Mod::get()->getPersistentDir() / "videos"; }

    // ------------------------------------------------------------------
    // lifecycle

    void Renderer::prepareQueued() {
        m_settings = RenderSettings::load();
        if (m_settings.validate().isOk()) {
            this->acquireView();
        }
    }

    void Renderer::startIfQueued() {
        if (!m_shouldStart) return;
        m_shouldStart = false;

        auto ret = this->start();
        if (ret.isErr()) {
            log::error("Failed to start recording: {}", ret.unwrapErr());
            // PlayLayer::init took the view for a render that never happened
            this->restoreView();
            FLAlertLayer::create("Renderer Error", fmt::format("Failed to start recording: {}", ret.unwrapErr()),
                                 "OK")
                ->show();
        }
    }

    void Renderer::abortStart() {
        m_recording = false;
        m_audioPending = false;
        m_audioEnabled = false;
        AudioRecorder::get()->detach();
        if (m_encoder) {
            m_encoder->cancel();
            m_encoder.reset();  // joins the encode thread
        }
        m_texture.destroy();
        m_ptsQueue.clear();
        this->restoreView();
    }

    geode::Result<> Renderer::start() {
        log::info("Starting renderer");

        this->finishStop();
        if (this->isBusy()) {
            return Err("A render is already in progress");
        }

        auto pl = PlayLayer::get();
        if (!pl) {
            return Err("Enter a level first");
        }

        m_settings = RenderSettings::load();
        GEODE_UNWRAP(m_settings.validate());

        // ---- output file
        std::string baseName = m_settings.autoVideoName
                                   ? formatVideoName(m_settings.videoNameTemplate, pl->m_level)
                                   : sanitizeFileName(m_settings.videoName);
        auto dir = this->videosDir();
        (void)asp::fs::createDirAll(dir);
        m_outputPath = dir / (baseName + "." + m_settings.extension());

        // ---- audio: the encoder needs FMOD's mixing rate now; FMOD itself is
        // switched to non-realtime mixing on the first recorded frame
        m_audioEnabled = false;
        m_audioPending = false;
        m_sampleRate = 0;
        {
            auto engine = FMODAudioEngine::get();
            int rate = 0;
            if (engine && engine->m_system &&
                engine->m_system->getSoftwareFormat(&rate, nullptr, nullptr) == FMOD_OK && rate > 0) {
                m_sampleRate = rate;
                m_audioPending = true;
            } else {
                log::warn("Recording without audio: FMOD is not available");
            }
        }

        // ---- encoder
        EncoderConfig config;
        config.path = m_outputPath.string();
        config.width = m_settings.width;
        config.height = m_settings.height;
        config.fps = m_settings.fps;
        config.bitrateMbps = m_settings.bitrateMbps;
        config.codec = m_settings.codec;
        config.container = m_settings.container;
        config.audioSampleRate = m_audioPending ? m_sampleRate : 0;
        config.audioInputChannels = 2;
        config.audioBitrate = 320'000;  // Silicate's AAC bitrate
        config.maxFrameDelay = std::max(1, RenderTexture::ringSizeFor(m_settings.width, m_settings.height) - 2);

        std::string error;
        m_encoder = VideoEncoder::create(
            config,
            [](int level, std::string const& message) {
                if (level >= 2) log::error("{}", message);
                else if (level == 1) log::warn("{}", message);
                else log::info("{}", message);
            },
            error);
        if (!m_encoder) {
            this->abortStart();
            return Err(error);
        }

        {
            std::lock_guard lock(m_doneMutex);
            m_encoderDone = false;
            m_encoderOk = false;
            m_encoderError.clear();
        }

        m_time = 0.0;
        m_endTime = 0.0;
        m_updateIndex = 0;
        m_seenFrames = 0;
        m_fadeThreshold = 0.0f;
        m_failedIssues = 0;
        m_ptsQueue.clear();

        // ---- view + capture
        CCSize renderSize(static_cast<float>(m_settings.width), static_cast<float>(m_settings.height));
        this->acquireView();
        resizeShaderLayer(renderSize);

        if (!m_texture.init(m_settings.width, m_settings.height, m_encoder->pixelBufferPool(), error)) {
            this->abortStart();
            return Err(error);
        }

        m_screenWidth = m_screenHeight = 0;
        m_recording = true;
        log::info("Rendering {}x{} @ {} fps to {}", m_settings.width, m_settings.height, m_settings.fps,
                  m_outputPath.string());
        return Ok();
    }

    void Renderer::signalStop() {
        if (!m_recording) return;
        m_recording = false;

        // hand everything still in flight on the GPU to the encoder
        this->flushPending();
        this->pushAudio();
        m_audioPending = false;
        m_audioEnabled = false;
        AudioRecorder::get()->detach();

        if (m_encoder) {
            m_encoder->finish([this](bool ok, std::string const& error) { this->onEncoderDone(ok, error); });
        }
        log::info("Render stopping after {} frames ({:.2f} s)", m_updateIndex, m_time);
    }

    void Renderer::ensureAudioAttached() {
        if (!m_audioPending) return;
        m_audioPending = false;

        auto audio = AudioRecorder::get();
        auto res = audio->attach(m_settings.musicVolume, m_settings.sfxVolume, m_settings.audioPreview);
        if (res.isErr()) {
            // the encoder pads the audio track with silence
            log::warn("Recording without audio: {}", res.unwrapErr());
            return;
        }
        if (audio->sampleRate() != m_sampleRate) {
            log::error("FMOD's mixing rate changed from {} Hz to {} Hz, recording without audio", m_sampleRate,
                       audio->sampleRate());
            audio->detach();
            return;
        }
        m_audioEnabled = true;
    }

    void Renderer::onEncoderDone(bool ok, std::string const& error) {
        // encode thread
        std::lock_guard lock(m_doneMutex);
        m_encoderOk = ok;
        m_encoderError = error;
        m_encoderDone = true;
    }

    void Renderer::finishStop() {
        if (!m_encoder) return;

        if (m_recording) {
            if (m_encoder->hasFailed()) {
                log::error("Encoder failed, stopping the render: {}", m_encoder->errorMessage());
                this->signalStop();
            }
            return;
        }

        if (!m_encoderDone) return;

        bool ok;
        std::string error;
        {
            std::lock_guard lock(m_doneMutex);
            ok = m_encoderOk;
            error = m_encoderError;
        }
        this->stop(ok, error);
    }

    void Renderer::stop(bool ok, std::string const& error) {
        log::info("Rendering has stopped. Cleaning up");

        m_texture.destroy();
        m_encoder.reset();
        m_ptsQueue.clear();
        m_overlay = nullptr;
        this->restoreView();
        CCDirector::get()->setNextDeltaTimeZero(true);

        if (ok) {
            m_lastVideo = m_outputPath;
            log::info("Video saved to {}", m_outputPath.string());
            Notification::create(
                fmt::format("Video saved: {}", m_outputPath.filename().value_or("").string()),
                NotificationIcon::Success, 3.0f)
                ->show();
            if (m_settings.shareWhenDone) {
                platform::presentShareSheet(m_outputPath.string());
            }
        } else {
            log::error("Render failed: {}", error);
            FLAlertLayer::create("Render Failed", error, "OK")->show();
        }

        if (m_settings.autoExitLevel) {
            m_shouldQuit = true;
        }

        platform::endBackgroundTask();
        log::info("Renderer cleanup done");
    }

    // ------------------------------------------------------------------
    // per frame

    bool Renderer::shouldRecordFrame(PlayLayer* pl) const {
        return m_recording && pl && !pl->m_isPaused && (pl->m_started || m_settings.recordBeforeStart);
    }

    void Renderer::beginDrawScene() {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &m_screenFbo);
        if (m_screenWidth <= 0 || m_screenHeight <= 0) {
            if (!queryFramebufferSize(m_screenFbo, m_screenWidth, m_screenHeight)) {
                CCSize size = m_viewResized ? m_originalScreen.screenSize
                                            : CCDirector::get()->getOpenGLView()->getFrameSize();
                m_screenWidth = static_cast<int>(size.width);
                m_screenHeight = static_cast<int>(size.height);
            }
            log::info("Preview target {}x{} (framebuffer {})", m_screenWidth, m_screenHeight, m_screenFbo);
        }
    }

    void Renderer::harvestCompleted() {
        if (!m_encoder) return;
        while (!m_ptsQueue.empty()) {
            CVPixelBufferRef buffer = m_texture.tryHarvest(false);
            if (!buffer) break;
            int64_t pts = m_ptsQueue.front();
            m_ptsQueue.pop_front();
            m_encoder->pushVideo(buffer, pts);
        }
    }

    void Renderer::flushPending() {
        if (!m_encoder) return;
        while (!m_ptsQueue.empty() && m_texture.inFlight() > 0) {
            CVPixelBufferRef buffer = m_texture.tryHarvest(true);
            if (!buffer) break;
            int64_t pts = m_ptsQueue.front();
            m_ptsQueue.pop_front();
            m_encoder->pushVideo(buffer, pts);
        }
    }

    bool Renderer::tryBeginFrame() {
        this->harvestCompleted();
        if (!m_encoder) return false;
        return m_texture.issuedCount() - m_encoder->videoFramesWritten() < m_texture.ringSize();
    }

    void Renderer::pushAudio() {
        auto audio = AudioRecorder::get();
        if (!m_audioEnabled || !audio->isAttached() || !m_encoder) return;
        auto& buffer = audio->collected();
        if (!buffer.empty()) {
            m_encoder->pushAudio(buffer.data(), buffer.size() / 2, audio->collectedStart());
        }
        audio->takeCollected();
    }

    void Renderer::capture() {
        m_ptsQueue.push_back(m_updateIndex - 1);
        bool ok = m_texture.issue(m_fadeThreshold, [] {
            if (auto scene = CCDirector::get()->getRunningScene()) {
                kmGLPushMatrix();
                scene->visit();
                kmGLPopMatrix();
            }
        });
        if (!ok) {
            m_ptsQueue.pop_back();
            if (++m_failedIssues >= 30) {
                log::error("Capture keeps failing, stopping the render");
                this->signalStop();
            }
        } else {
            m_failedIssues = 0;
        }
    }

    void Renderer::update(PlayLayer* pl) {
        if (!this->isRecording() || !pl) return;

        bool started = pl->m_started || (m_settings.recordBeforeStart && m_seenFrames >= 2);
        m_seenFrames++;  // GD adds two "fade" frames
        if (pl->m_isPaused || !started) return;

        m_time = static_cast<double>(++m_updateIndex) * this->getDtExact();

        // Silicate also waited for its replay to run out of queued inputs; a
        // bot-agnostic renderer uses the level completion (or the Stop button)
        bool levelOver = pl->m_hasCompletedLevel && m_settings.stopOnComplete;

        if (levelOver) {
            if (m_endTime >= m_settings.afterEnd) {
                this->signalStop();
                return;
            }
            m_endTime += this->getDtExact();
        }

        double fadeOut = 1.0;
        if (levelOver) {
            fadeOut = m_settings.fadeOut == 0
                          ? 1.0
                          : std::clamp((m_settings.afterEnd - m_endTime) / m_settings.fadeOut, 0.0, 1.0);
        }
        double fadeIn = m_settings.fadeIn == 0 ? 1.0 : std::clamp(m_time / m_settings.fadeIn, 0.0, 1.0);
        m_fadeThreshold = static_cast<float>(std::min(fadeIn, fadeOut));

        if (m_audioEnabled) {
            // mix audio up to the end of this video frame (exact sample index)
            int64_t target = (m_updateIndex * static_cast<int64_t>(m_sampleRate)) / m_settings.fps;
            AudioRecorder::get()->advance(this->getDt(), target, m_fadeThreshold);
            this->pushAudio();
        }

        this->capture();
    }

    void Renderer::displayPreview() {
        if (!m_texture.isInitialized()) return;

        if (m_settings.showPreview) {
            m_texture.displayPreview(m_screenFbo, m_screenWidth, m_screenHeight);
        } else {
            GLint fbo = 0;
            GLfloat clear[4];
            glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
            glGetFloatv(GL_COLOR_CLEAR_VALUE, clear);
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m_screenFbo));
            glClearColor(0.f, 0.f, 0.f, 1.f);
            glClear(GL_COLOR_BUFFER_BIT);
            glClearColor(clear[0], clear[1], clear[2], clear[3]);
            glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo));
        }

        this->drawOverlay();
    }

    void Renderer::drawOverlay() {
        if (!m_overlay) {
            m_overlay = CCLabelBMFont::create("", "chatFont.fnt");
            if (!m_overlay) return;
            m_overlay->setAnchorPoint({0.f, 1.f});
            m_overlay->setColor({255, 90, 90});
            m_overlayCounter = 0;
        }

        if (m_overlayCounter++ % 10 == 0) {
            int total = static_cast<int>(m_time);
            std::string text = fmt::format("REC {:02}:{:02}  {} frames  {}x{}@{}", total / 60, total % 60,
                                           m_updateIndex, m_settings.width, m_settings.height, m_settings.fps);
            if (m_recording && m_encoder) {
                auto backlog = m_texture.issuedCount() - m_encoder->videoFramesWritten();
                if (backlog >= m_texture.ringSize()) text += "  (encoding...)";
            }
            m_overlay->setString(text.c_str());
        }

        GLint fbo = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &fbo);
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(m_screenFbo));
        this->withOriginalView([&] {
            auto winSize = CCDirector::get()->getWinSize();
            m_overlay->setScale(0.55f);
            m_overlay->setPosition({6.f, winSize.height - 4.f});
            kmGLPushMatrix();
            m_overlay->visit();
            kmGLPopMatrix();
        });
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(fbo));
    }
}
