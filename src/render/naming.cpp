// Quartz Renderer - iOS port of the Silicate renderer.
// Copyright (C) 2026 peony and Silicate contributors (original renderer, GPL-3.0)
// Copyright (C) 2026 Quartz Renderer contributors (iOS port)
// SPDX-License-Identifier: GPL-3.0-only
#include "naming.hpp"

#include <Geode/Geode.hpp>
#include <Geode/utils/random.hpp>
#include <Geode/utils/string.hpp>

using namespace geode::prelude;

namespace quartz {
    static std::string difficultyName(GJDifficulty d) {
        switch (d) {
            case GJDifficulty::NA: return "NA";
            case GJDifficulty::Auto: return "Auto";
            case GJDifficulty::Easy: return "Easy";
            case GJDifficulty::Normal: return "Normal";
            case GJDifficulty::Hard: return "Hard";
            case GJDifficulty::Harder: return "Harder";
            case GJDifficulty::Insane: return "Insane";
            case GJDifficulty::Demon: return "Demon";
            case GJDifficulty::DemonEasy: return "DemonEasy";
            case GJDifficulty::DemonMedium: return "DemonMedium";
            case GJDifficulty::DemonInsane: return "DemonInsane";
            case GJDifficulty::DemonExtreme: return "DemonExtreme";
        }
        return "Unknown";
    }

    std::string formatVideoName(std::string const& tmpl, GJGameLevel* level) {
        namespace str = geode::utils::string;

        std::string formatted = tmpl;
        int randomNumber = geode::utils::random::generate<int>(0, 999'999'999);

        if (level) {
            formatted = str::replace(formatted, "%name%", std::string(level->m_levelName));
            formatted = str::replace(formatted, "%difficulty%", difficultyName(level->m_difficulty));
            formatted = str::replace(formatted, "%id%", std::to_string(level->m_levelID.value()));
            formatted = str::replace(formatted, "%creator%", std::string(level->m_creatorName));
        }
        formatted = str::replace(formatted, "%rand%", std::to_string(randomNumber));

        return sanitizeFileName(formatted);
    }

    std::string sanitizeFileName(std::string name) {
        for (auto& c : name) {
            switch (c) {
                case '/': case '\\': case ':': case '*': case '?':
                case '"': case '<': case '>': case '|':
                    c = '_';
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) c = '_';
                    break;
            }
        }
        // no leading dots (hidden files) and no empty names
        while (!name.empty() && name.front() == '.') name.erase(name.begin());
        if (name.empty()) name = "video";
        if (name.size() > 180) name.resize(180);
        return name;
    }
}
