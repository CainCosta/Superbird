/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <string_view>
#include <vector>

namespace Superbird::Ai {

enum class ToolGroup : uint8_t {
    Read,
    Tabs,
    Act,
    // The site tools that only read: what is kept, the page's elements and styles, and the guide.
    SiteRead,
    // The site tools that try or keep a theme or script.
    Site,
};

struct ToolProperty {
    std::string_view name;
    std::string_view type; // "string", "integer", "number", "boolean", or "array" (of strings)
    std::string_view description;
    bool required { false };
    // When not empty, the values the property may have, separated by "|".
    std::string_view choices {};
};

struct ToolSpec {
    std::string_view name;
    ToolGroup group;
    std::string_view description;
    std::vector<ToolProperty> properties;
};

// The tools of the connection, in the order they are listed. evaluate is the one tool that runs JavaScript an AI wrote
// in a page, and it refuses a page with a password field, since page script can read one.
std::vector<ToolSpec> const& tool_specs();
ToolSpec const* find_tool(std::string_view name);

// The tools as the "tools/list" answer carries them.
Json tool_list_json();

// Nothing when the arguments fit the tool's schema (required ones present, each of the right type, choices respected),
// otherwise what to tell the AI.
std::optional<std::string> validate_arguments(ToolSpec const&, Json const& arguments);

}
