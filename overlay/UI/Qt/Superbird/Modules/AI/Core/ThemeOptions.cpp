/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/ThemeOptions.h>

#include <algorithm>
#include <cctype>

namespace Superbird::Ai {

std::optional<std::string> why_theme_options_are_refused(size_t options, size_t labels)
{
    if (options < MIN_THEME_OPTIONS)
        return "Offer at least " + std::to_string(MIN_THEME_OPTIONS) + " options. For one theme, use try_theme and save_theme.";
    if (options > MAX_THEME_OPTIONS)
        return "Offer at most " + std::to_string(MAX_THEME_OPTIONS) + " options at once.";
    if (labels != 0 && labels != options)
        return std::string("Give one label per option, in the same order, or leave labels out.");
    return std::nullopt;
}

static std::string_view trimmed(std::string_view text)
{
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.front())))
        text.remove_prefix(1);
    while (!text.empty() && std::isspace(static_cast<unsigned char>(text.back())))
        text.remove_suffix(1);
    return text;
}

std::string theme_option_label(std::string_view given, std::string_view name)
{
    auto label = trimmed(given);
    if (label.empty())
        label = trimmed(name);
    std::string result;
    size_t characters = 0;
    for (size_t i = 0; i < label.size(); ++i) {
        auto byte = static_cast<unsigned char>(label[i]);
        // NB: Counted in characters, not bytes, so a label is never cut inside one.
        if ((byte & 0xC0) != 0x80 && ++characters > MAX_THEME_OPTION_LABEL) {
            while (!result.empty() && result.back() == ' ')
                result.pop_back();
            return result + "…";
        }
        result += (byte < 0x20) ? ' ' : static_cast<char>(byte);
    }
    return result;
}

std::vector<std::string> theme_swatches(std::string_view css, size_t limit)
{
    std::vector<std::string> colors;
    for (size_t at = css.find('#'); at != std::string_view::npos && colors.size() < limit; at = css.find('#', at + 1)) {
        // NB: Only in a declaration's value, never in a selector such as #main or #fade: a colon comes before it in
        //     the same declaration, and no block opens after it.
        auto before = at == 0 ? ' ' : css[at - 1];
        if (before != ':' && before != ' ' && before != ',' && before != '(')
            continue;
        auto opener = css.find_last_of(":;{}", at);
        if (opener == std::string_view::npos || css[opener] != ':')
            continue;
        auto closer = css.find_first_of(";{}", at);
        if (closer != std::string_view::npos && css[closer] == '{')
            continue;
        size_t end = at + 1;
        while (end < css.size() && std::isxdigit(static_cast<unsigned char>(css[end])))
            ++end;
        auto digits = css.substr(at + 1, end - at - 1);
        if (end < css.size() && (std::isalnum(static_cast<unsigned char>(css[end])) || css[end] == '-' || css[end] == '_'))
            continue;
        // NB: In a value, a hex color ends at a semicolon, space, comma, parenthesis or the end of a block; anything
        //     else is an id selector that happens to be hex, such as #fade {.
        auto after = end < css.size() ? css[end] : ';';
        if (after != ';' && after != ' ' && after != ',' && after != ')' && after != '}' && after != '!' && after != '\n')
            continue;
        std::string color = "#";
        if (digits.size() == 3 || digits.size() == 4) {
            for (size_t i = 0; i < 3; ++i) {
                color += digits[i];
                color += digits[i];
            }
        } else if (digits.size() == 6 || digits.size() == 8) {
            color += digits.substr(0, 6);
        } else {
            continue;
        }
        std::transform(color.begin(), color.end(), color.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        if (std::find(colors.begin(), colors.end(), color) == colors.end())
            colors.push_back(std::move(color));
    }
    return colors;
}

std::string theme_pick_message(std::string_view label, std::optional<int64_t> saved_id, std::string_view problem)
{
    std::string message = "I picked “" + std::string(label) + "”.";
    if (saved_id)
        return message + " Superbird saved it as theme id " + std::to_string(*saved_id) + ", and the other options were not saved.";
    return message + " Superbird could not save it: " + std::string(problem) + " Fix that and save it with save_theme.";
}

}
