// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include <Geode/Geode.hpp>
#include <Geode/modify/PauseLayer.hpp>

#include "../render/renderer.hpp"
#include "../ui/RenderPopup.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzPauseLayer : Modify<QuartzPauseLayer, PauseLayer> {
    void customSetup() override {
        PauseLayer::customSetup();

        auto renderer = Renderer::get();
        auto button = CCMenuItemExt::createSpriteExtra(createRecordButtonSprite(renderer->isBusy()), [this](auto) {
            if (auto popup = RenderPopup::create(this)) popup->show();
        });
        button->setID("quartz-render-button"_spr);

        // with geode.node-ids installed, join the right-hand button column
        if (auto menu = this->getChildByID("right-button-menu")) {
            menu->addChild(button);
            menu->updateLayout();
            return;
        }

        auto winSize = CCDirector::get()->getWinSize();
        auto menu = CCMenu::create();
        menu->setID("quartz-render-menu"_spr);
        menu->setPosition({winSize.width - 32.f, 32.f});
        menu->addChild(button);
        this->addChild(menu, 10);
    }

    void goEdit() {
        auto renderer = Renderer::get();
        if (renderer->isRecording()) renderer->signalStop();
        renderer->restoreView();
        PauseLayer::goEdit();
    }
};
