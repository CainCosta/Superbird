/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// Versions of a theme an agent offers the person to compare (offer_theme_options): the AI pane shows each as a card,
// hovering one shows it on the page, and only the one the person clicks is saved.

// Two unless the person asks for more; enough to compare, and few enough for the cards to fit the pane.
static constexpr size_t MIN_THEME_OPTIONS = 2;
static constexpr size_t MAX_THEME_OPTIONS = 8;
// The longest label a card shows; a longer one is cut.
static constexpr size_t MAX_THEME_OPTION_LABEL = 40;

// Nothing when an offer of this many options, with this many labels, may be shown; otherwise what to tell the AI.
std::optional<std::string> why_theme_options_are_refused(size_t options, size_t labels);

// The label a card shows: the one given, trimmed and cut to MAX_THEME_OPTION_LABEL characters, or the theme's @name.
std::string theme_option_label(std::string_view given, std::string_view name);

// Up to `limit` colors the CSS sets, as #rrggbb, in the order it first names them: the card's swatches. Hex colors
// only (#rgb, #rgba, #rrggbb, #rrggbbaa, alpha dropped), each once.
std::vector<std::string> theme_swatches(std::string_view css, size_t limit = 4);

// What the agent is told, as the person's message, when they pick one: which option (counted from 0 here, from 1 in
// the message), and whether it was saved, with the theme's id when known. Never any text the agent wrote.
std::string theme_pick_message(size_t index, bool saved, std::optional<int64_t> saved_id);

}
