/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

struct ToolContent {
    enum class Kind : uint8_t {
        Text,
        Image,
    };
    Kind kind { Kind::Text };
    // The text, or the picture as base64.
    std::string data;
    std::string mime_type;
};

struct ToolResult {
    std::vector<ToolContent> content;
    bool is_error { false };

    static ToolResult text(std::string text);
    static ToolResult error(std::string text);
    static ToolResult image(std::string base64, std::string mime_type);
};

// A result's content as MCP lists it: {"type":"text","text":…} or {"type":"image","data":…,"mimeType":…}.
Json tool_content_json(ToolResult const&);

// What a session asks of the browser. The call finishes when it calls done, which may be later, on another turn of the
// event loop, but exactly once.
class McpBackend {
public:
    virtual ~McpBackend() = default;
    virtual void call_tool(std::string_view name, Json const& arguments, std::function<void(ToolResult)> done) = 0;
};

// One client's conversation with the connection: the Model Context Protocol over JSON-RPC, a message at a time. The
// session knows nothing of sockets, people or tabs; the backend decides what a call may do.
class McpSession {
public:
    explicit McpSession(McpBackend&);

    // Handles one message, and calls send with each message to send back: none for a notification.
    void handle_message(std::string_view message, std::function<void(std::string)> send);

    static constexpr std::string_view SERVER_NAME = "superbird";

private:
    void handle_request(Json const& id, std::string const& method, Json const& params, std::function<void(std::string)> send);

    McpBackend& m_backend;
};

}
