// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include <Geode/Geode.hpp>

#include "platform/ios.hpp"
#include "render/pass.hpp"
#include "render/renderer.hpp"

using namespace geode::prelude;

$on_mod(Loaded) {
    quartz::setGLLogger([](int level, std::string const& message) {
        if (level >= quartz::LogError) log::error("{}", message);
        else if (level == quartz::LogWarn) log::warn("{}", message);
        else log::info("{}", message);
    });

    // The hardware encoder is not available in the background. If the game
    // leaves the foreground during a render, finish and save what was
    // recorded instead of risking a broken file.
    quartz::platform::onWillResignActive([] {
        auto renderer = quartz::Renderer::get();
        if (renderer->isRecording()) {
            log::warn("The game is leaving the foreground, finishing the render");
            quartz::platform::beginBackgroundTask();
            renderer->signalStop();
        }
    });

    log::info("Quartz Renderer loaded (renderer ported from Silicate 1.1.0)");
}
