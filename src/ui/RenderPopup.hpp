// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Replacement for Silicate's ImGui "Render" tab (tabby), which does not exist
// on iOS: Start / Start Here / Stop map to Restart & Record / Record Here /
// Stop & Save; everything else lives in the Geode mod settings.
#pragma once

#include <Geode/Geode.hpp>
#include <Geode/ui/Popup.hpp>

namespace quartz {
    class RenderPopup : public geode::Popup {
       public:
        static RenderPopup* create(PauseLayer* pauseLayer);

       protected:
        bool init(PauseLayer* pauseLayer);
        void onRestartRecord();
        void onRecordHere();

        PauseLayer* m_pauseLayer = nullptr;
    };

    // small "REC" button sprite used in the pause menu and on the level page
    cocos2d::CCNode* createRecordButtonSprite(bool active);
}
