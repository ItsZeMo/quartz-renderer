// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <functional>
#include <string>

namespace quartz::platform {
    // Runs `callback` synchronously on the main thread when the app is about
    // to resign active (notification centre, control centre, app switcher,
    // home). Uses UIApplicationWillResignActiveNotification instead of hooking
    // AppDelegate::applicationWillResignActive: on iOS that function is a
    // single 4-byte branch to AppDelegate::pauseGame, and patching it
    // overwrote pauseGame and crashed the game.
    void onWillResignActive(std::function<void()> callback);

    // Opens the iOS share sheet (Save to Files, AirDrop, ...) for a file.
    // "Save Video" (Photos) is only offered when the host app declares the
    // photo library usage keys, otherwise iOS would terminate the game.
    void presentShareSheet(std::string const& file);

    // Keeps the app alive for a while after it leaves the foreground so the
    // encoder can finish writing the file.
    void beginBackgroundTask();
    void endBackgroundTask();
}
