// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
//
// While the view is resized to the output resolution, touch coordinates
// would be converted with the wrong scale. Handle them with the real view.
#include <Geode/Geode.hpp>
#include <Geode/modify/CCEGLViewProtocol.hpp>

#include "../render/renderer.hpp"

using namespace geode::prelude;
using namespace quartz;

struct QuartzEGLView : Modify<QuartzEGLView, CCEGLViewProtocol> {
    void handleTouchesBegin(int num, int* ids, float* xs, float* ys, double timestamp) override {
        Renderer::get()->withOriginalView(
            [&] { CCEGLViewProtocol::handleTouchesBegin(num, ids, xs, ys, timestamp); });
    }

    void handleTouchesMove(int num, int* ids, float* xs, float* ys, double timestamp) override {
        Renderer::get()->withOriginalView(
            [&] { CCEGLViewProtocol::handleTouchesMove(num, ids, xs, ys, timestamp); });
    }

    void handleTouchesEnd(int num, int* ids, float* xs, float* ys, double timestamp) override {
        Renderer::get()->withOriginalView(
            [&] { CCEGLViewProtocol::handleTouchesEnd(num, ids, xs, ys, timestamp); });
    }

    void handleTouchesCancel(int num, int* ids, float* xs, float* ys, double timestamp) override {
        Renderer::get()->withOriginalView(
            [&] { CCEGLViewProtocol::handleTouchesCancel(num, ids, xs, ys, timestamp); });
    }
};
