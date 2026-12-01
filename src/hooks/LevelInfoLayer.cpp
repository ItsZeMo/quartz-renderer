// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Silicate's "Start" button outside a level queued the render until the
// next level started ("Waiting to enter level..."). Here the REC button on
// the level page arms the renderer; it starts with the attempt.
#include <Geode/Geode.hpp>
#include <Geode/modify/LevelInfoLayer.hpp>
#include <Geode/ui/Notification.hpp>

#include "../render/renderer.hpp"
#include "../ui/RenderPopup.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzLevelInfoLayer : Modify<QuartzLevelInfoLayer, LevelInfoLayer> {
    struct Fields {
        CCMenuItemSpriteExtra* m_recordButton = nullptr;
    };

    bool init(GJGameLevel* level, bool challenge) {
        if (!LevelInfoLayer::init(level, challenge)) return false;

        auto button = CCMenuItemExt::createSpriteExtra(createRecordButtonSprite(Renderer::get()->isQueued()),
                                                       [this](auto) { this->onToggleRender(); });
        button->setID("quartz-render-button"_spr);
        m_fields->m_recordButton = button;

        if (auto menu = this->getChildByID("left-side-menu")) {
            menu->addChild(button);
            menu->updateLayout();
            return true;
        }

        auto winSize = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("quartz-render-menu"_spr);
        menu->setPosition({32.f, winSize.height / 2.f - 90.f});
        menu->addChild(button);
        this->addChild(menu, 10);
        return true;
    }

    void onToggleRender() {
        auto renderer = Renderer::get();
        if (renderer->isBusy()) {
            Notification::create("A render is still finishing", NotificationIcon::Warning)->show();
            return;
        }

        if (renderer->isQueued()) {
            renderer->cancelQueuedStart();
            Notification::create("Render disarmed", NotificationIcon::None)->show();
        } else {
            auto settings = RenderSettings::load();
            if (auto res = settings.validate(); res.isErr()) {
                FLAlertLayer::create("Renderer Error", res.unwrapErr(), "OK")->show();
                return;
            }
            renderer->queueStart();
            Notification::create(fmt::format("Render armed ({}x{} @ {} fps): press Play", settings.width,
                                             settings.height, settings.fps),
                                 NotificationIcon::Success)
                ->show();
        }

        if (auto button = m_fields->m_recordButton) {
            button->setNormalImage(createRecordButtonSprite(renderer->isQueued()));
        }
    }
};
