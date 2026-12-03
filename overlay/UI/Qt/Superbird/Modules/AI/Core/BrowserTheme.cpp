/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/BrowserTheme.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace Superbird::Ai {

namespace {

std::optional<double> channel(std::string_view hex, size_t at)
{
    int value = 0;
    for (size_t index = at; index < at + 2; ++index) {
        auto c = hex[index];
        int digit = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10
            : c >= 'A' && c <= 'F'                                        ? c - 'A' + 10
                                                                          : -1;
        if (digit < 0)
            return std::nullopt;
        value = value * 16 + digit;
    }
    auto srgb = value / 255.0;
    return srgb <= 0.04045 ? srgb / 12.92 : std::pow((srgb + 0.055) / 1.055, 2.4);
}

std::optional<double> luminance(std::string_view hex)
{
    if (hex.size() != 7 || hex[0] != '#')
        return std::nullopt;
    auto r = channel(hex, 1);
    auto g = channel(hex, 3);
    auto b = channel(hex, 5);
    if (!r || !g || !b)
        return std::nullopt;
    return 0.2126 * *r + 0.7152 * *g + 0.0722 * *b;
}

Json colors_json(std::vector<std::pair<std::string, std::string>> const& colors)
{
    auto object = Json::object();
    for (auto const& [role, color] : colors)
        object.set(role, Json::string(color));
    return object;
}

}

std::string browser_color(std::vector<std::pair<std::string, std::string>> const& colors, std::string_view role)
{
    for (auto const& [name, color] : colors) {
        if (name == role)
            return color;
    }
    return {};
}

double contrast_ratio(std::string_view a, std::string_view b)
{
    auto first = luminance(a);
    auto second = luminance(b);
    if (!first || !second)
        return 1;
    auto lighter = std::max(*first, *second);
    auto darker = std::min(*first, *second);
    return (lighter + 0.05) / (darker + 0.05);
}

Json browser_theme_json(BrowserTheme const& theme)
{
    auto result = Json::object();
    result.set("appearance", Json::string(theme.dark ? "dark" : "light"));
    result.set("color_theme", Json::string(theme.color_theme));
    result.set("websites_asked_for", Json::string(theme.website_color_scheme));
    result.set("accent", Json::string(theme.accent));
    result.set("accent_fill", Json::string(theme.accent_fill));
    result.set("chrome", colors_json(theme.chrome));
    result.set("panel", colors_json(theme.panel));

    // NB: The page sits in the toolbar's frame, so the toolbar's color is the page's background; menus and cards are
    //     the panels; the address field is a raised surface. Links take the accent and filled buttons its deep fill.
    std::vector<std::pair<std::string, std::string>> roles {
        { "background", browser_color(theme.chrome, "toolbar") },
        { "surface", browser_color(theme.panel, "surface") },
        { "raised", browser_color(theme.chrome, "field") },
        { "border", browser_color(theme.panel, "separator") },
        { "text", browser_color(theme.chrome, "text") },
        { "muted", browser_color(theme.chrome, "muted") },
        { "link", theme.accent },
        { "button", theme.accent_fill },
        { "button_text", "#ffffff" },
        { "hover", browser_color(theme.chrome, "hover") },
    };
    result.set("site_roles", colors_json(roles));

    auto background = browser_color(roles, "background");
    auto exact_ratio = contrast_ratio(theme.accent, background);
    // NB: Rounded down, so a ratio just under 4.5 never reads as 4.5.
    auto ratio = std::floor(exact_ratio * 10) / 10;
    result.set("accent_contrast_on_background", Json::number(ratio));
    std::string notes = "Match a site by role: give the site_roles colors to the site's own background, surfaces, borders, text, links and buttons, in this appearance. ";
    // NB: Judged on the exact ratio, since 4.47 rounds to 4.5 and is still too faint for link text.
    notes += exact_ratio >= 4.5 ? "The accent is clear enough for link text on the background. "
                          : "The accent is under 4.5:1 on the background, so use it for fills, borders and focus, and keep link text in a lighter or darker shade of it that reaches 4.5:1. ";
    if (theme.color_theme == "neutral")
        notes += "The neutral color theme has no tint: the match is the grays and the accent alone. ";
    notes += "Images and media stay as they are.";
    result.set("notes", Json::string(std::move(notes)));
    return result;
}

}
