/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// The browser's own look, as the browser_theme tool tells it: whether the interface is light or dark, the color theme
// the person picked in Settings, its accent, and the colors of the chrome and the panels. A theme that matches the
// browser takes its colors from here, so the AI never has to guess them from a picture.
struct BrowserTheme {
    bool dark { false };
    std::string color_theme;                                 // "neutral", "harbor", "moss" and the others of Settings
    std::string website_color_scheme;                        // "light", "dark" or "system": what pages are asked for
    std::string accent;                                      // #rrggbb, for focus, selection and what is marked
    std::string accent_fill;                                 // #rrggbb, an accent white text stays clear on
    std::vector<std::pair<std::string, std::string>> chrome; // role, #rrggbb
    std::vector<std::pair<std::string, std::string>> panel;  // role, #rrggbb
};

// The color of a role, or empty.
std::string browser_color(std::vector<std::pair<std::string, std::string>> const&, std::string_view role);

// The WCAG contrast ratio of two #rrggbb colors, from 1 to 21; 1 when either is not one.
double contrast_ratio(std::string_view a, std::string_view b);

// What the tool answers: the theme, and the roles a site's theme maps them to (background, surface, raised, border,
// text, muted, link, button), each with its color, and how clear the accent is on the background.
Json browser_theme_json(BrowserTheme const&);

}
