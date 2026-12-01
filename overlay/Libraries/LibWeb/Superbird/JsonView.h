/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Superbird::JsonView {

struct Rendering {
    // A collapsible tree of the value, as HTML. Every piece of text in it is escaped.
    std::string tree_html;
    // The value re-indented with two spaces, as plain text.
    std::string pretty_text;
};

// Renders a JSON text, or returns nothing if it isn't valid JSON (or nests deeper than the viewer will follow).
// Numbers keep the exact text they had in the source.
std::optional<Rendering> render(std::string_view json);

}
