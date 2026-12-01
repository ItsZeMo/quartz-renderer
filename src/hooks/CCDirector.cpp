// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Port of Silicate's hooks/CCDirector.cpp. While rendering, a frame no longer
// follows wall-clock time: the scheduler is advanced by exactly 1/FPS, the
// scene is captured off-screen and a preview is shown instead.
#include <Geode/Geode.hpp>
#include <Geode/modify/CCDirector.hpp>

#include "../render/renderer.hpp"

using namespace geode::prelude;
using namespace quartz;

// The recording path skips cocos' calculateDeltaTime, so the first normal
// frame afterwards (pause menu, end of the render) would see the whole render
// as one huge delta. Tell cocos to start that frame from zero instead.
static bool s_lastFrameWasRender = false;

struct QuartzDirector : Modify<QuartzDirector, CCDirector> {
    static void onModify(auto& self) {
        // run outside other drawScene hooks: while rendering we own the frame
        (void)self.setHookPriority("cocos2d::CCDirector::drawScene", Priority::VeryEarly);
    }

    void drawScene() {
        auto renderer = Renderer::get();
        renderer->finishStop();

        if (renderer->m_shouldQuit) {
            renderer->m_shouldQuit = false;
            geode::queueInMainThread([] {
                if (auto pl = PlayLayer::get()) pl->onQuit();
            });
        }

        auto playLayer = PlayLayer::get();
        if (!playLayer) {
            renderer->restoreView();
            this->leaveRenderPath();
            return CCDirector::drawScene();
        }

        if (renderer->shouldRecordFrame(playLayer)) {
            float dt = renderer->getDt();
            s_lastFrameWasRender = true;

            renderer->beginDrawScene();
            renderer->acquireView();

            if (!renderer->tryBeginFrame()) {
                // the encoder is behind: show the last frame, don't advance
                renderer->displayPreview();
                m_pobOpenGLView->swapBuffers();
                return;
            }

            // first recorded frame: from now on FMOD mixes in lockstep with the video
            renderer->ensureAudioAttached();

            if (!m_bPaused) {
                this->setDeltaTime(dt);
                renderer->setInRenderStep(true);
                m_pScheduler->update(dt);
                renderer->setInRenderStep(false);
            }

            if (m_pNextScene) {
                this->setNextScene();
            }

            // the step may have quit the level
            renderer->update(PlayLayer::get());

            renderer->displayPreview();
            m_pobOpenGLView->swapBuffers();
            return;
        }

        renderer->restoreView();
        this->leaveRenderPath();
        CCDirector::drawScene();
    }

    void leaveRenderPath() {
        if (s_lastFrameWasRender) {
            s_lastFrameWasRender = false;
            this->setNextDeltaTimeZero(true);
        }
    }
};
