// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <string>

class GJGameLevel;

namespace quartz {
    // Ported from Silicate's Renderer::start(): expands %name%, %difficulty%,
    // %id%, %creator% and %rand% in the video name template.
    std::string formatVideoName(std::string const& tmpl, GJGameLevel* level);

    // Replaces characters that are not allowed (or awkward) in file names.
    std::string sanitizeFileName(std::string name);
}
