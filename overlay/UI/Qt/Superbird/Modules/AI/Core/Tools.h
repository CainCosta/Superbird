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
};

struct ToolProperty {
    std::string_view name;
    std::string_view type; // "string", "integer", "number" or "boolean"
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

// The tools of the connection, in the order they are listed. There is no tool that runs JavaScript in a page, since
// page script can read any password field.
std::vector<ToolSpec> const& tool_specs();
ToolSpec const* find_tool(std::string_view name);

// The tools as the "tools/list" answer carries them.
Json tool_list_json();

// Nothing when the arguments fit the tool's schema (required ones present, each of the right type, choices respected),
// otherwise what to tell the AI.
std::optional<std::string> validate_arguments(ToolSpec const&, Json const& arguments);

}
