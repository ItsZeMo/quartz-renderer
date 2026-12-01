// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Renderer lifecycle hooks, from Silicate's hooks/PlayLayer.cpp.
#include <Geode/Geode.hpp>
#include <Geode/modify/PlayLayer.hpp>

#include "../render/renderer.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzPlayLayer : Modify<QuartzPlayLayer, PlayLayer> {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        auto renderer = Renderer::get();
        if (renderer->isQueued()) {
            FMODAudioEngine::get()->stopAllMusic(true);
            FMODAudioEngine::get()->stopAllEffects();
            // lay the level out for the output resolution from the start
            renderer->prepareQueued();
        }

        if (!PlayLayer::init(level, dontCreateObjects)) {
            if (renderer->isQueued()) {
                renderer->cancelQueuedStart();
                renderer->restoreView();
            }
            return false;
        }
        return true;
    }

    void setupHasCompleted() {
        Renderer::get()->startIfQueued();
        PlayLayer::setupHasCompleted();
    }

    void onQuit() {
        auto renderer = Renderer::get();
        if (renderer->isRecording()) {
            renderer->signalStop();
        }
        renderer->cancelQueuedStart();
        renderer->restoreView();
        PlayLayer::onQuit();
    }

    void pauseGame(bool unfocused) {
        // the pause menu is shown at the real screen size
        Renderer::get()->restoreView();
        PlayLayer::pauseGame(unfocused);
    }
};
