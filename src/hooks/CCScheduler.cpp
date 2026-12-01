// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Silicate drove the game through its own bot updater. A bot-agnostic
// renderer has to coexist with other bots instead, and some of them change
// the frame time (e.g. a speedhack multiplies dt in its own
// CCScheduler::update hook). Running last, right before the original, this
// hook puts the exact render delta back while a render step is running.
#include <Geode/Geode.hpp>
#include <Geode/modify/CCScheduler.hpp>

#include "../render/renderer.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzScheduler : Modify<QuartzScheduler, CCScheduler> {
    static void onModify(auto& self) {
        (void)self.setHookPriority("cocos2d::CCScheduler::update", Priority::Last);
    }

    void update(float dt) override {
        auto renderer = Renderer::get();
        if (renderer->inRenderStep() && renderer->settings().lockDelta) {
            dt = renderer->getDt();
        }
        CCScheduler::update(dt);
    }
};
