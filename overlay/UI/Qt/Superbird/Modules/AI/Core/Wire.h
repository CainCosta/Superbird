/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/McpSession.h>

#include <optional>
#include <string>
#include <string_view>

namespace Superbird::Ai {

// What superbird-mcp and the browser say to each other on the private socket: one JSON object a line. The browser
// never speaks the Model Context Protocol itself; the bridge does, and passes each tool call on.
struct WireRequest {
    int64_t id { 0 };
    std::string tool;
    Json arguments;
};

std::string serialize_wire_request(WireRequest const&);
std::optional<WireRequest> parse_wire_request(std::string_view);

struct WireResponse {
    int64_t id { 0 };
    ToolResult result;
};

std::string serialize_wire_response(WireResponse const&);
std::optional<WireResponse> parse_wire_response(std::string_view);

// Where the browser listens, and the bridge connects: SUPERBIRD_AI_SOCKET when set, otherwise a file in the person's
// own data folder. A path too long for a socket falls back to one in /tmp named for the user.
std::string socket_path();

}
