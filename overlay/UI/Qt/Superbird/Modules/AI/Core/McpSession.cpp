/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/McpSession.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>

namespace Superbird::Ai {

ToolResult ToolResult::text(std::string text)
{
    return { { { ToolContent::Kind::Text, std::move(text), {} } }, false };
}

ToolResult ToolResult::error(std::string text)
{
    return { { { ToolContent::Kind::Text, std::move(text), {} } }, true };
}

ToolResult ToolResult::image(std::string base64, std::string mime_type)
{
    return { { { ToolContent::Kind::Image, std::move(base64), std::move(mime_type) } }, false };
}

static Json reply(Json const& id, Json result)
{
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("id", id);
    message.set("result", std::move(result));
    return message;
}

static Json failure(Json const& id, int code, std::string text)
{
    auto error = Json::object();
    error.set("code", Json::integer(code));
    error.set("message", Json::string(std::move(text)));
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("id", id);
    message.set("error", std::move(error));
    return message;
}

static Json result_json(ToolResult const& result)
{
    auto content = Json::array();
    for (auto const& item : result.content) {
        auto entry = Json::object();
        if (item.kind == ToolContent::Kind::Text) {
            entry.set("type", Json::string("text"));
            entry.set("text", Json::string(item.data));
        } else {
            entry.set("type", Json::string("image"));
            entry.set("data", Json::string(item.data));
            entry.set("mimeType", Json::string(item.mime_type));
        }
        content.append(std::move(entry));
    }
    auto json = Json::object();
    json.set("content", std::move(content));
    json.set("isError", Json::boolean(result.is_error));
    return json;
}

McpSession::McpSession(McpBackend& backend)
    : m_backend(backend)
{
}

void McpSession::handle_message(std::string_view message, std::function<void(std::string)> send)
{
    auto parsed = Json::parse(message);
    if (!parsed || !parsed->is_object()) {
        send(failure(Json::null(), -32700, "Parse error").serialize());
        return;
    }
    auto const* id = parsed->find("id");
    auto method = parsed->string_at("method");
    if (!method) {
        // A reply to a request this side never made.
        return;
    }
    if (!id || id->is_null()) {
        // A notification, which is never answered.
        return;
    }
    auto const* params = parsed->find("params");
    handle_request(*id, *method, params ? *params : Json::object(), std::move(send));
}

void McpSession::handle_request(Json const& id, std::string const& method, Json const& params, std::function<void(std::string)> send)
{
    if (method == "initialize") {
        // NB: A client gets the protocol version it asked for when this connection knows it, otherwise the newest one.
        auto requested = params.string_at("protocolVersion").value_or("");
        std::string version = "2025-06-18";
        for (std::string_view known : { "2025-06-18", "2025-03-26", "2024-11-05" }) {
            if (requested == known)
                version = requested;
        }
        auto tools = Json::object();
        tools.set("listChanged", Json::boolean(false));
        auto prompts = Json::object();
        prompts.set("listChanged", Json::boolean(false));
        auto capabilities = Json::object();
        capabilities.set("tools", std::move(tools));
        capabilities.set("prompts", std::move(prompts));
        auto info = Json::object();
        info.set("name", Json::string(std::string(SERVER_NAME)));
        info.set("version", Json::string("1"));
        auto result = Json::object();
        result.set("protocolVersion", Json::string(version));
        result.set("capabilities", std::move(capabilities));
        result.set("serverInfo", std::move(info));
        result.set("instructions", Json::string("Tools to read and use the tabs of the Superbird browser. Call read_page to see a page and get refs for click and type. Password fields, private windows and the browser's own pages are never available. To make a per-site theme or user script for the person, read the skill make-a-theme or make-a-script first (call site_guide, or use the prompt of the same name); scripts need the person's approval in Superbird, themes do not."));
        send(reply(id, std::move(result)).serialize());
        return;
    }
    if (method == "ping") {
        send(reply(id, Json::object()).serialize());
        return;
    }
    if (method == "tools/list") {
        send(reply(id, tool_list_json()).serialize());
        return;
    }
    if (method == "prompts/list") {
        auto list = Json::array();
        for (auto const& skill : skills()) {
            auto argument = Json::object();
            argument.set("name", Json::string("request"));
            argument.set("description", Json::string("What the person wants, in their words."));
            argument.set("required", Json::boolean(false));
            auto arguments = Json::array();
            arguments.append(std::move(argument));
            auto prompt = Json::object();
            prompt.set("name", Json::string(std::string(skill.name)));
            prompt.set("description", Json::string(std::string(skill.description)));
            prompt.set("arguments", std::move(arguments));
            list.append(std::move(prompt));
        }
        auto result = Json::object();
        result.set("prompts", std::move(list));
        send(reply(id, std::move(result)).serialize());
        return;
    }
    if (method == "prompts/get") {
        auto name = params.string_at("name");
        auto const* skill = name ? find_skill(*name) : nullptr;
        if (!skill) {
            send(failure(id, -32602, "Unknown prompt").serialize());
            return;
        }
        std::string text(skill->markdown);
        auto const* arguments = params.find("arguments");
        if (arguments) {
            if (auto request = arguments->string_at("request"); request && !request->empty())
                text += "\n\nThe person asks: " + *request;
        }
        auto content = Json::object();
        content.set("type", Json::string("text"));
        content.set("text", Json::string(std::move(text)));
        auto message = Json::object();
        message.set("role", Json::string("user"));
        message.set("content", std::move(content));
        auto messages = Json::array();
        messages.append(std::move(message));
        auto result = Json::object();
        result.set("description", Json::string(std::string(skill->description)));
        result.set("messages", std::move(messages));
        send(reply(id, std::move(result)).serialize());
        return;
    }
    if (method == "tools/call") {
        auto name = params.string_at("name");
        if (!name) {
            send(failure(id, -32602, "Missing tool name").serialize());
            return;
        }
        auto const* spec = find_tool(*name);
        if (!spec) {
            send(failure(id, -32602, "Unknown tool " + *name).serialize());
            return;
        }
        auto const* arguments_member = params.find("arguments");
        auto arguments = arguments_member ? *arguments_member : Json::object();
        if (auto problem = validate_arguments(*spec, arguments)) {
            send(reply(id, result_json(ToolResult::error(*problem))).serialize());
            return;
        }
        m_backend.call_tool(*name, arguments, [id, send = std::move(send)](ToolResult result) {
            send(reply(id, result_json(result)).serialize());
        });
        return;
    }
    send(failure(id, -32601, "Method not found").serialize());
}

}
