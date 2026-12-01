// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// Port of Silicate's hooks/FMODAudioEngine.cpp.
#include <Geode/Geode.hpp>
#include <Geode/modify/FMODAudioEngine.hpp>

#include "../render/dsp.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzAudioEngine : Modify<QuartzAudioEngine, FMODAudioEngine> {
    static void onModify(auto& self) {
        // innermost, so other mods' hooks still run their own logic
        (void)self.setHookPriority("FMODAudioEngine::update", Priority::Last);
    }

    void update(float dt) override {
        // while rendering, only the renderer may advance the audio engine
        if (AudioRecorder::get()->shouldBlockEngineUpdate()) return;
        FMODAudioEngine::update(dt);
    }
};

static FMOD_RESULT systemUpdateDetour(FMOD::System* self) {
    return AudioRecorder::get()->onSystemUpdate(self);
}

$execute {
#ifdef GEODE_IS_IOS
    // FMOD is statically linked into GD on iOS. GEODE_MOD_STATIC_HOOK leaves a
    // marker so the JIT-less launcher can patch this address ahead of time,
    // and hooks it at runtime when JIT is available. 0x5f0498 is
    // FMOD::System::update in GD 2.2091 (bindings/2.2091/FMOD.bro).
    auto result = GEODE_MOD_STATIC_HOOK(0x5f0498, &systemUpdateDetour, FMOD::System::update);
#else
    auto result = Mod::get()->hook(
        reinterpret_cast<void*>(geode::addresser::getNonVirtual(&FMOD::System::update)),
        &systemUpdateDetour, "FMOD::System::update");
#endif
    if (!result) {
        log::error("Failed to hook FMOD::System::update, renders will have no audio: {}", result.unwrapErr());
    }
}
