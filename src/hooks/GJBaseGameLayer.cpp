// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include <Geode/Geode.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>

#include "../render/renderer.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzGameLayer : Modify<QuartzGameLayer, GJBaseGameLayer> {
    // Silicate creates the background with the original view so it is scaled
    // for the real screen. On iOS the output can also be wider than the
    // screen (16:9 video on a 4:3 iPad), so use whichever view is wider:
    // the background then always covers the whole frame.
    void createBackground(int background) {
        auto renderer = Renderer::get();
        if (!renderer->isViewAcquired()) {
            return GJBaseGameLayer::createBackground(background);
        }

        auto const& s = renderer->settings();
        auto window = renderer->originalViewSize();
        float renderAspect = static_cast<float>(s.width) / static_cast<float>(s.height);
        float windowAspect = window.height > 0 ? window.width / window.height : renderAspect;

        if (windowAspect >= renderAspect) {
            renderer->withOriginalView([&] { GJBaseGameLayer::createBackground(background); });
        } else {
            GJBaseGameLayer::createBackground(background);
        }
    }
};
