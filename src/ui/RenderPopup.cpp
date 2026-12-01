// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "RenderPopup.hpp"

#include <Geode/ui/BasedButtonSprite.hpp>
#include <Geode/ui/GeodeUI.hpp>
#include <Geode/utils/file.hpp>

#include "../platform/ios.hpp"
#include "../render/renderer.hpp"

using namespace geode::prelude;

namespace quartz {
    cocos2d::CCNode* createRecordButtonSprite(bool active) {
        auto label = CCLabelBMFont::create("REC", "bigFont.fnt");
        label->setScale(0.45f);
        if (active) label->setColor({255, 80, 80});
        return CircleButtonSprite::create(label, active ? CircleBaseColor::Pink : CircleBaseColor::Gray,
                                          CircleBaseSize::Small);
    }

    RenderPopup* RenderPopup::create(PauseLayer* pauseLayer) {
        auto ret = new RenderPopup();
        if (ret->init(pauseLayer)) {
            ret->autorelease();
            return ret;
        }
        delete ret;
        return nullptr;
    }

    static CCMenuItemSpriteExtra* makeButton(char const* text, char const* texture, float scale,
                                             geode::Function<void(CCMenuItemSpriteExtra*)> callback) {
        auto sprite = ButtonSprite::create(text, "goldFont.fnt", texture, scale);
        return CCMenuItemExt::createSpriteExtra(sprite, std::move(callback));
    }

    bool RenderPopup::init(PauseLayer* pauseLayer) {
        if (!Popup::init(330.f, 240.f)) return false;
        m_pauseLayer = pauseLayer;
        this->setTitle("Quartz Renderer");

        auto renderer = Renderer::get();
        auto s = renderer->isBusy() ? renderer->settings() : RenderSettings::load();

        auto info = CCLabelBMFont::create(
            fmt::format("{}x{} @ {} fps  |  {} {:.0f} Mbps  |  .{}", s.width, s.height, s.fps,
                        s.codec == VideoCodec::HEVC ? "HEVC" : "H.264", s.bitrateMbps, s.extension())
                .c_str(),
            "chatFont.fnt");
        info->setScale(0.7f);
        m_mainLayer->addChildAtPosition(info, Anchor::Top, {0.f, -46.f});

        std::string status;
        if (renderer->isRecording()) {
            status = fmt::format("Recording: {} frames ({:.1f} s)", renderer->framesCaptured(),
                                 renderer->recordedSeconds());
        } else if (renderer->isFinishing()) {
            status = "Finishing the video...";
        } else {
            status = "Ready";
        }
        auto statusLabel = CCLabelBMFont::create(status.c_str(), "goldFont.fnt");
        statusLabel->setScale(0.5f);
        m_mainLayer->addChildAtPosition(statusLabel, Anchor::Top, {0.f, -66.f});

        if (renderer->isBusy()) {
            auto stop = makeButton("Stop & Save", "GJ_button_06.png", 0.8f, [this](auto) {
                Renderer::get()->signalStop();
                this->onClose(nullptr);
            });
            m_buttonMenu->addChildAtPosition(stop, Anchor::Center, {0.f, 4.f});
            stop->setEnabled(renderer->isRecording());
        } else {
            auto restart = makeButton("Restart & Record", "GJ_button_01.png", 0.75f,
                                      [this](auto) { this->onRestartRecord(); });
            auto here = makeButton("Record Here", "GJ_button_02.png", 0.75f, [this](auto) { this->onRecordHere(); });
            m_buttonMenu->addChildAtPosition(restart, Anchor::Center, {0.f, 16.f});
            m_buttonMenu->addChildAtPosition(here, Anchor::Center, {0.f, -20.f});
        }

        auto settings = makeButton("Settings", "GJ_button_04.png", 0.55f,
                                   [](auto) { geode::openSettingsPopup(Mod::get()); });
        auto folder = makeButton("Folder", "GJ_button_04.png", 0.55f, [](auto) {
            auto dir = Renderer::get()->videosDir();
            (void)asp::fs::createDirAll(dir);
            if (!geode::utils::file::openFolder(dir)) {
                FLAlertLayer::create("Videos", fmt::format("Your videos are in:\n{}", dir.string()), "OK")->show();
            }
        });
        m_buttonMenu->addChildAtPosition(settings, Anchor::Bottom, {-95.f, 26.f});
        m_buttonMenu->addChildAtPosition(folder, Anchor::Bottom, {0.f, 26.f});

        auto last = renderer->lastVideo();
        auto share = makeButton("Share Last", "GJ_button_04.png", 0.55f, [last](auto) {
            if (!last.empty()) platform::presentShareSheet(last.string());
        });
        share->setEnabled(!last.empty());
        if (last.empty()) share->setOpacity(120);
        m_buttonMenu->addChildAtPosition(share, Anchor::Bottom, {95.f, 26.f});

        return true;
    }

    static bool startRenderOrAlert() {
        auto res = Renderer::get()->start();
        if (res.isErr()) {
            FLAlertLayer::create("Renderer Error", fmt::format("Failed to start recording: {}", res.unwrapErr()),
                                 "OK")
                ->show();
            return false;
        }
        return true;
    }

    void RenderPopup::onRestartRecord() {
        Ref<PauseLayer> pauseLayer = m_pauseLayer;
        this->onClose(nullptr);
        // the popup may already be released here: don't touch `this` below
        if (!startRenderOrAlert()) return;

        auto pl = PlayLayer::get();
        if (pauseLayer && pauseLayer->getParent() && pl) {
            if (pl->m_isPracticeMode) pauseLayer->onRestartFull(nullptr);
            else pauseLayer->onRestart(nullptr);
        } else if (pl) {
            pl->resetLevel();
        }
    }

    void RenderPopup::onRecordHere() {
        Ref<PauseLayer> pauseLayer = m_pauseLayer;
        this->onClose(nullptr);
        // the popup may already be released here: don't touch `this` below
        if (!startRenderOrAlert()) return;

        if (pauseLayer && pauseLayer->getParent()) {
            pauseLayer->onResume(nullptr);
        }
    }
}
