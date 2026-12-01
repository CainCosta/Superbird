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

namespace Superbird::JsonView {

struct Rendering {
    // A collapsible tree of the value, as HTML. Every piece of text in it is escaped.
    std::string tree_html;
    // The value re-indented with two spaces, as plain text.
    std::string pretty_text;
};

struct Options {
    // Whether to build the tree. Without it, tree_html stays empty and only the pretty text is built.
    bool build_tree { true };
    // The most each output may grow to, in bytes. Indentation can make the pretty text hundreds of times bigger than
    // the source, and the tree's markup is tens of times bigger, so a viewer passes budgets it can afford to show.
    size_t max_tree_size { SIZE_MAX };
    size_t max_pretty_size { SIZE_MAX };
};

enum class Failure {
    Invalid,
    TooDeep,
    TooLarge,
};

struct Result {
    std::optional<Rendering> rendering;
    // Why there is no rendering, when there isn't one.
    Failure failure { Failure::Invalid };
};

Result render(std::string_view json, Options const&);

// Renders a JSON text, or returns nothing if it isn't valid JSON (or nests deeper than the viewer will follow).
// Numbers keep the exact text they had in the source.
std::optional<Rendering> render(std::string_view json);

}
