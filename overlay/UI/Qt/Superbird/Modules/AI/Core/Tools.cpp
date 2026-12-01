/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>

namespace Superbird::Ai {

static constexpr std::string_view TAB_ID_DESCRIPTION = "The tab to use, from list_tabs. Leave out for the tab showing in the front window.";
static constexpr std::string_view REF_DESCRIPTION = "The element's ref from read_page, such as e42.";

static ToolProperty tab_id()
{
    return { "tab_id", "string", TAB_ID_DESCRIPTION };
}

std::vector<ToolSpec> const& tool_specs()
{
    static std::vector<ToolSpec> const specs = {
        { "list_tabs", ToolGroup::Read, "Lists the open tabs of normal windows: id, title, address, which one is showing, and where it sits (its workspace or tree-tab branch). Private windows never appear.", {} },
        { "read_page", ToolGroup::Read, "Reads a page as an outline of its elements with their roles and names. Elements you can use have a ref such as e42 for click, type and the other tools. Password fields show no value.", { tab_id() } },
        { "page_text", ToolGroup::Read, "Reads the text of a page, without its structure.", { tab_id() } },
        { "screenshot", ToolGroup::Read, "Takes a picture of the page as it shows now.", { tab_id() } },
        { "find_text", ToolGroup::Read, "Finds text on a page and tells where, with the ref of the nearest element you can use.", { tab_id(), { "text", "string", "The text to find, ignoring case.", true } } },
        { "wait_for", ToolGroup::Read, "Waits until text shows on the page or goes away, or for a number of seconds, then reads nothing. Gives up after 30 seconds.", { tab_id(), { "text", "string", "Wait until this text shows on the page." }, { "text_gone", "string", "Wait until this text no longer shows on the page." }, { "seconds", "number", "How long to wait, or the longest to wait for text. At most 30." } } },

        { "open_tab", ToolGroup::Tabs, "Opens a tab at a web address and shows it unless background is true.", { { "url", "string", "The address to open. Web addresses only. Leave out for a new tab page." }, { "background", "boolean", "Open without switching to the tab." } } },
        { "select_tab", ToolGroup::Tabs, "Shows a tab.", { { "tab_id", "string", "The tab to show, from list_tabs.", true } } },
        { "close_tab", ToolGroup::Tabs, "Closes a tab.", { { "tab_id", "string", "The tab to close, from list_tabs.", true } } },
        { "navigate", ToolGroup::Tabs, "Takes a tab to an address, back, forward, or reloads it.", { tab_id(), { "action", "string", "What to do. Defaults to url.", false, "url|back|forward|reload" }, { "url", "string", "The address, when action is url. Web addresses only." } } },

        { "click", ToolGroup::Act, "Clicks an element.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true } } },
        { "type", ToolGroup::Act, "Types text into a field. Never into a password field.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true }, { "text", "string", "The text to type.", true }, { "clear", "boolean", "Replace what the field holds instead of adding to it." }, { "submit", "boolean", "Press Enter after typing." } } },
        { "press_key", ToolGroup::Act, "Presses a key in the page, such as Enter, Tab, Escape, ArrowDown, PageDown or a single letter. Shift+ can come first. Refused while a password field has the focus.", { tab_id(), { "key", "string", "The key.", true } } },
        { "select_option", ToolGroup::Act, "Chooses an option of a list or drop-down.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true }, { "option", "string", "The option's text.", true } } },
        { "hover", ToolGroup::Act, "Moves the pointer over an element.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true } } },
        { "scroll", ToolGroup::Act, "Scrolls the page, or brings an element into view.", { tab_id(), { "direction", "string", "Which way to scroll.", false, "up|down|left|right" }, { "amount", "integer", "How far, in pixels. Defaults to a screen." }, { "ref", "string", "An element to bring into view instead." } } },
        { "handle_dialog", ToolGroup::Act, "Answers an alert, confirm or prompt a page is showing.", { tab_id(), { "action", "string", "Accept or dismiss it.", true, "accept|dismiss" }, { "text", "string", "The answer for a prompt." } } },
    };
    return specs;
}

ToolSpec const* find_tool(std::string_view name)
{
    for (auto const& spec : tool_specs()) {
        if (spec.name == name)
            return &spec;
    }
    return nullptr;
}

static std::vector<std::string_view> split_choices(std::string_view choices)
{
    std::vector<std::string_view> result;
    while (!choices.empty()) {
        auto bar = choices.find('|');
        result.push_back(choices.substr(0, bar));
        if (bar == std::string_view::npos)
            break;
        choices.remove_prefix(bar + 1);
    }
    return result;
}

Json tool_list_json()
{
    auto tools = Json::array();
    for (auto const& spec : tool_specs()) {
        auto properties = Json::object();
        auto required = Json::array();
        for (auto const& property : spec.properties) {
            auto entry = Json::object();
            entry.set("type", Json::string(std::string(property.type)));
            entry.set("description", Json::string(std::string(property.description)));
            if (!property.choices.empty()) {
                auto values = Json::array();
                for (auto choice : split_choices(property.choices))
                    values.append(Json::string(std::string(choice)));
                entry.set("enum", std::move(values));
            }
            properties.set(std::string(property.name), std::move(entry));
            if (property.required)
                required.append(Json::string(std::string(property.name)));
        }
        auto schema = Json::object();
        schema.set("type", Json::string("object"));
        schema.set("properties", std::move(properties));
        if (!required.items().empty())
            schema.set("required", std::move(required));

        auto annotations = Json::object();
        annotations.set("readOnlyHint", Json::boolean(spec.group == ToolGroup::Read));
        annotations.set("openWorldHint", Json::boolean(true));

        auto tool = Json::object();
        tool.set("name", Json::string(std::string(spec.name)));
        tool.set("description", Json::string(std::string(spec.description)));
        tool.set("inputSchema", std::move(schema));
        tool.set("annotations", std::move(annotations));
        tools.append(std::move(tool));
    }
    auto result = Json::object();
    result.set("tools", std::move(tools));
    return result;
}

std::optional<std::string> validate_arguments(ToolSpec const& spec, Json const& arguments)
{
    if (!arguments.is_object() && !arguments.is_null())
        return std::string("The arguments must be an object.");
    for (auto const& property : spec.properties) {
        auto const* value = arguments.find(property.name);
        if (!value || value->is_null()) {
            if (property.required)
                return "Missing argument \"" + std::string(property.name) + "\".";
            continue;
        }
        bool fits = false;
        if (property.type == "string")
            fits = value->is_string();
        else if (property.type == "boolean")
            fits = value->is_boolean();
        else if (property.type == "integer" || property.type == "number")
            fits = value->is_number();
        if (!fits)
            return "Argument \"" + std::string(property.name) + "\" must be a " + std::string(property.type) + ".";
        if (!property.choices.empty()) {
            bool listed = false;
            for (auto choice : split_choices(property.choices)) {
                if (value->as_string() == choice)
                    listed = true;
            }
            if (!listed)
                return "Argument \"" + std::string(property.name) + "\" must be one of " + std::string(property.choices) + ".";
        }
    }
    return std::nullopt;
}

}
