/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Wire.h>

#include <cstdlib>
#include <unistd.h>

namespace Superbird::Ai {

std::string serialize_wire_request(WireRequest const& request)
{
    auto json = Json::object();
    json.set("id", Json::integer(request.id));
    json.set("tool", Json::string(request.tool));
    json.set("arguments", request.arguments);
    return json.serialize();
}

std::optional<WireRequest> parse_wire_request(std::string_view line)
{
    auto json = Json::parse(line);
    if (!json || !json->is_object())
        return std::nullopt;
    auto id = json->integer_at("id");
    auto tool = json->string_at("tool");
    if (!id || !tool)
        return std::nullopt;
    auto const* arguments = json->find("arguments");
    return WireRequest { *id, *tool, arguments && arguments->is_object() ? *arguments : Json::object() };
}

std::string serialize_wire_response(WireResponse const& response)
{
    auto content = Json::array();
    for (auto const& item : response.result.content) {
        auto entry = Json::object();
        entry.set("type", Json::string(item.kind == ToolContent::Kind::Text ? "text" : "image"));
        entry.set(item.kind == ToolContent::Kind::Text ? "text" : "data", Json::string(item.data));
        if (item.kind == ToolContent::Kind::Image)
            entry.set("mimeType", Json::string(item.mime_type));
        content.append(std::move(entry));
    }
    auto json = Json::object();
    json.set("id", Json::integer(response.id));
    json.set("content", std::move(content));
    json.set("isError", Json::boolean(response.result.is_error));
    return json.serialize();
}

std::optional<WireResponse> parse_wire_response(std::string_view line)
{
    auto json = Json::parse(line);
    if (!json || !json->is_object())
        return std::nullopt;
    auto id = json->integer_at("id");
    auto const* content = json->find("content");
    if (!id || !content || !content->is_array())
        return std::nullopt;
    WireResponse response;
    response.id = *id;
    response.result.is_error = json->boolean_at("isError").value_or(false);
    for (auto const& item : content->items()) {
        auto type = item.string_at("type");
        if (type == "text") {
            response.result.content.push_back({ ToolContent::Kind::Text, item.string_at("text").value_or(""), {} });
        } else if (type == "image") {
            response.result.content.push_back({ ToolContent::Kind::Image, item.string_at("data").value_or(""), item.string_at("mimeType").value_or("image/png") });
        }
    }
    return response;
}

std::string socket_path()
{
    if (auto const* override_path = std::getenv("SUPERBIRD_AI_SOCKET"); override_path && *override_path)
        return override_path;

    std::string home = std::getenv("HOME") ? std::getenv("HOME") : "";
    std::string path;
#if defined(__APPLE__)
    path = home + "/Library/Application Support/Superbird/ai.sock";
#else
    if (auto const* runtime = std::getenv("XDG_RUNTIME_DIR"); runtime && *runtime)
        path = std::string(runtime) + "/superbird-ai.sock";
    else
        path = home + "/.local/share/Superbird/ai.sock";
#endif
    // NB: sun_path holds 104 bytes on macOS and 108 on Linux, with the end mark.
    if (home.empty() || path.size() > 100)
        path = "/tmp/superbird-ai-" + std::to_string(getuid()) + ".sock";
    return path;
}

}
