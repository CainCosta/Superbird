/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>

#include <algorithm>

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
        { "list_tabs", ToolGroup::Read, "Lists the open tabs of normal windows: id, title, address, which one is showing, whether it is in the AI workspace (in_ai_workspace), which tab opened it (opened_by), and where it sits (its workspace or tree-tab branch). Private windows never appear.", {} },
        { "read_page", ToolGroup::Read, "Reads a page as an outline of its elements with their roles and names. Elements you can use have a ref such as e42 for click, type and the other tools. Password fields show no value.", { tab_id() } },
        { "page_text", ToolGroup::Read, "Reads the text of a page, without its structure.", { tab_id() } },
        { "screenshot", ToolGroup::Read, "Takes a picture of the page as it shows now, of one element (ref), or of the whole page (full_page).", { tab_id(), { "ref", "string", "Only this element, cropped to its box: its ref from read_page." }, { "full_page", "boolean", "The whole page, not only what shows." } } },
        { "find_text", ToolGroup::Read, "Finds text on a page and tells where, with the ref of the nearest element you can use.", { tab_id(), { "text", "string", "The text to find, ignoring case.", true } } },
        { "console_logs", ToolGroup::Read, "Reads the tab's console: messages, warnings, errors and uncaught exceptions, the latest 500. Superbird starts listening the first time you ask, and then the page also sends what it printed before.", { tab_id(), { "level", "string", "all (the default) or errors, which keeps warnings, errors and exceptions.", false, "all|errors" }, { "clear", "boolean", "Forget the messages read so far, after reading them." } } },
        { "network_log", ToolGroup::Read, "Lists the tab's requests, the latest 500: method, address, status, type, size, timing and failure. Superbird starts listening the first time you ask; reload the tab to see its loads. Authorization, Cookie, Set-Cookie and token headers are always hidden.", { tab_id(), { "filter", "string", "Only requests whose address holds this text." }, { "include_bodies", "boolean", "Add headers and the start of text response bodies (16 KB each), with secret-looking values hidden. Request bodies are never shown." } } },
        { "cookies", ToolGroup::Read, "Lists the cookies a page or address gets: name, domain, path, flags and expiry. The value of an HttpOnly cookie is hidden.", { tab_id(), { "url", "string", "An address to list the cookies of, instead of a tab's." } } },
        { "storage", ToolGroup::Read, "Reads what a page keeps in localStorage, sessionStorage or IndexedDB (database and store names), values cut to 1 KB.", { tab_id(), { "kind", "string", "Which storage. Defaults to local.", false, "local|session|indexeddb" } } },
        { "get_html", ToolGroup::Read, "Returns the HTML of the page, or of the first element a CSS selector matches, cut to 64 KB. What fields hold and the code of inline scripts are left out; an iframe is marked where its own page starts.", { tab_id(), { "selector", "string", "A CSS selector with tags, ids, classes, attributes and combinators. Defaults to the whole page." } } },
        { "layout", ToolGroup::Read, "Tells how the first element a selector matches is laid out: its box in CSS pixels, display, position, overflow, z-index, and its flex or grid setup, with how many elements match.", { tab_id(), { "selector", "string", "A CSS selector.", true } } },
        { "accessibility_audit", ToolGroup::Read, "Quick accessibility checks of the page: images without text alternatives, buttons, links and fields without names, headings that skip a level, and targets under 24 by 24 pixels. Each finding has a ref.", { tab_id() } },
        { "survey_site", ToolGroup::Read, "Explores the tab's site: opens up to 8 of its pages in the AI workspace (the addresses you give in urls first, then the home page, then one page of each kind its links lead to) and tells how they are built: address shapes (/products/:param), a layout fingerprint of each page (html and body classes, landmarks, data- attributes), which shapes share a layout, and the subdomains linked and whether their chrome matches. With look_for, it also counts what each CSS selector finds on every page, so you learn where an element shows before you hide or restyle it. With keep_open, the pages stay open as tabs to try a theme on and look at. Use it before choosing how wide a theme or script should reach, and before deciding something is not on the site.", { tab_id(), { "pages", "integer", "How many pages to sample, 1 to 8. Defaults to 6." }, { "urls", "array", "Addresses of the site to open first, such as a search result or a video page, where what you look for should show." }, { "look_for", "array", "CSS selectors to count on every page, at most 10, such as ytd-reel-shelf-renderer." }, { "keep_open", "boolean", "Leave the pages open in the AI workspace and give their tab ids, to try a theme on all of them. Close them with close_tab when you are done." } } },
        { "list_downloads", ToolGroup::Read, "Lists the latest downloads: address, where the file went, and how far it got.", {} },
        { "browser_theme", ToolGroup::Read, "Tells how Superbird itself looks right now: light or dark, the color theme the person picked (neutral, harbor, moss and the others), the accent, and the colors of the toolbar, sidebar, text and panels, with the roles a site's theme maps them to (site_roles: background, surface, raised, border, text, muted, link, button, hover) and how clear the accent is on the background. Call it whenever the person asks to match a site to the browser, their colors or their theme.", {} },
        { "debugger_state", ToolGroup::Read, "Tells whether the tab is paused in the debugger, and if so why and where: the call stack, top first, with each frame's function, address, line and column.", { tab_id() } },
        { "get_scope", ToolGroup::Read, "Reads the variables in scope of a frame of a paused tab (0 is the top), each scope's names and values, values cut to 2 KB.", { tab_id(), { "frame", "integer", "Which frame, from debugger_state. Defaults to 0." } } },
        { "performance_stats", ToolGroup::Read, "Reads how a tab performs: its process's CPU, memory, frames per second and network rate, and the page's load timing (first byte, DOM ready, load, first paints), its slowest resources and its number of elements.", { tab_id() } },
        { "wait_for", ToolGroup::Read, "Waits until text shows on the page or goes away, or for a number of seconds, then reads nothing. Gives up after 30 seconds.", { tab_id(), { "text", "string", "Wait until this text shows on the page." }, { "text_gone", "string", "Wait until this text no longer shows on the page." }, { "seconds", "number", "How long to wait, or the longest to wait for text. At most 30." } } },

        { "open_tab", ToolGroup::Tabs, "Opens a tab at a web address. By default it opens in the AI workspace, out of the person's way: their workspace and the tab they look at stay as they are, and tabs the page opens from it join it. Pass the tab_id it returns to every later call. Use where current only when the person asked to see the page.", { { "url", "string", "The address to open. Web addresses only. Leave out for a new tab page." }, { "where", "string", "ai_workspace (the default) or current, the person's own workspace.", false, "ai_workspace|current" }, { "background", "boolean", "With where current: open without switching to the tab." } } },
        { "show_ai_workspace", ToolGroup::Tabs, "Switches the front window to the AI workspace, so the person sees the tabs you work in. Only when the person asks to see them.", {} },
        { "select_tab", ToolGroup::Tabs, "Shows a tab.", { { "tab_id", "string", "The tab to show, from list_tabs.", true } } },
        { "close_tab", ToolGroup::Tabs, "Closes a tab.", { { "tab_id", "string", "The tab to close, from list_tabs.", true } } },
        { "navigate", ToolGroup::Tabs, "Takes a tab to an address, back, forward, or reloads it.", { tab_id(), { "action", "string", "What to do. Defaults to url.", false, "url|back|forward|reload" }, { "url", "string", "The address, when action is url. Web addresses only." } } },

        { "click", ToolGroup::Act, "Clicks an element: a left click by default, or a right or middle click, or a double click. A right click reaches the page only; no browser menu opens.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true }, { "button", "string", "Which button. Defaults to left.", false, "left|right|middle" }, { "count", "integer", "1 for a click (the default), 2 for a double click." } } },
        { "click_at", ToolGroup::Act, "Clicks at a point of the page, in CSS pixels from the top left of what shows, for what has no ref (a canvas, a map).", { tab_id(), { "x", "number", "Pixels from the left.", true }, { "y", "number", "Pixels from the top.", true }, { "button", "string", "Which button. Defaults to left.", false, "left|right|middle" }, { "count", "integer", "1 for a click (the default), 2 for a double click." } } },
        { "drag", ToolGroup::Act, "Drags an element to another element or to a point, with the mouse, as for sliders, sortable lists and drag and drop.", { tab_id(), { "from_ref", "string", "The element to drag, from read_page.", true }, { "to_ref", "string", "The element to drop it on." }, { "to_x", "number", "Or the point to drop it at: pixels from the left." }, { "to_y", "number", "Pixels from the top." } } },
        { "type", ToolGroup::Act, "Types text into a field. Never into a password field.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true }, { "text", "string", "The text to type.", true }, { "clear", "boolean", "Replace what the field holds instead of adding to it." }, { "submit", "boolean", "Press Enter after typing." } } },
        { "press_key", ToolGroup::Act, "Presses a key in the page, such as Enter, Tab, Escape, ArrowDown, PageDown or a single letter, with Shift+, Ctrl+, Alt+ or Meta+ (Command on a Mac) in front if needed, as in Ctrl+a. The key reaches the page only, never the browser's own shortcuts. Refused while a password field has the focus.", { tab_id(), { "key", "string", "The key.", true } } },
        { "select_option", ToolGroup::Act, "Chooses an option of a list or drop-down.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true }, { "option", "string", "The option's text.", true } } },
        { "hover", ToolGroup::Act, "Moves the pointer over an element.", { tab_id(), { "ref", "string", REF_DESCRIPTION, true } } },
        { "scroll", ToolGroup::Act, "Scrolls the page, or brings an element into view.", { tab_id(), { "direction", "string", "Which way to scroll.", false, "up|down|left|right" }, { "amount", "integer", "How far, in pixels. Defaults to a screen." }, { "ref", "string", "An element to bring into view instead." } } },
        { "keyboard_nav_audit", ToolGroup::Act, "Presses Tab through the page, up to a number of times, and reports the focus order, keyboard traps, focus that leaves the page, and stops without a visible focus outline. It moves the page's focus.", { tab_id(), { "steps", "integer", "How many times to press Tab, 1 to 100. Defaults to 40." } } },
        { "set_breakpoint", ToolGroup::Act, "Sets (or with remove, takes away) a breakpoint in a script of the page, by the script's address and line. The page pauses there when it runs it; then use debugger_state, get_scope, step and resume. Only your breakpoints pause the page, not its debugger statements. A page left paused is let go after a minute. Refused while DevTools is open on the tab, or on a page with a password field.", { tab_id(), { "url", "string", "The script's address, as in network_log or the frames of debugger_state.", true }, { "line", "integer", "The line, from 1.", true }, { "column", "integer", "The column, if the line holds several statements." }, { "remove", "boolean", "Take the breakpoint away instead." } } },
        { "step", ToolGroup::Act, "Runs a paused tab one step: over the next statement, into the call it makes, or out of the current function, and tells where it paused.", { tab_id(), { "how", "string", "over (the default), into or out.", false, "over|into|out" } } },
        { "resume", ToolGroup::Act, "Lets a paused tab run on until its next breakpoint.", { tab_id() } },
        { "detach_debugger", ToolGroup::Act, "Takes the debugger off the tab: its breakpoints go and a paused page runs on.", { tab_id() } },
        { "evaluate", ToolGroup::Act, "Runs JavaScript in the page and returns its value: a string, number or boolean as it is, an object as its class and a preview, so wrap one in JSON.stringify(...) to read it whole (64 KB at most). Use it to read state the other tools cannot reach; for lasting changes to a site, make a theme or script. Refused on a page with a password field.", { tab_id(), { "expression", "string", "The JavaScript to run, as typed in a console.", true } } },
        { "handle_dialog", ToolGroup::Act, "Answers an alert, confirm or prompt a page is showing.", { tab_id(), { "action", "string", "Accept or dismiss it.", true, "accept|dismiss" }, { "text", "string", "The answer for a prompt." } } },

        { "list_customizations", ToolGroup::SiteRead, "Lists the themes and scripts the person keeps in Superbird: id, kind, name, whether it is on, who made it, and the sites it covers. Read the site_guide first when you are about to make one.", { { "kind", "string", "Only themes or only scripts.", false, "theme|script" }, { "url", "string", "Only the ones that run at this address." } } },
        { "get_customization", ToolGroup::SiteRead, "Reads one theme or script in full: its source, whether it is on, and its earlier versions with who made each.", { { "id", "integer", "The id from list_customizations.", true } } },
        { "inspect_page", ToolGroup::SiteRead, "Lists the elements of a page, or of the part a selector names, with their tags, ids, classes and main attributes, to write a theme or script against. Never shows field values, and shows a password field only as a password field.", { tab_id(), { "selector", "string", "A CSS selector for where to start, with tags, ids, classes, attributes and combinators. Defaults to body." }, { "depth", "integer", "How many levels to show, 1 to 6. Defaults to 3." } } },
        { "computed_style", ToolGroup::SiteRead, "Reads the style the page declares for the first element a selector matches: the rules of the page's own style elements that match it, and its style attribute, in order, then the rules of the person's themes for the page. Rules whose selector tests what a value or content attribute holds are left out. Style sheets in other files, browser defaults, inherited values and :hover-type rules are not included, so use screenshot to see the result. Refused for a password field.", { tab_id(), { "selector", "string", "A CSS selector with tags, ids, classes, attributes and combinators. No pseudo-classes.", true }, { "properties", "string", "CSS property names separated by commas, such as color, background-color. Defaults to all declared." } } },
        { "check_scope", ToolGroup::SiteRead, "Tells which addresses a theme or script would run on, before you save it: for each address or tab given, whether its @-moz-document or @match rules take it. For a theme and an open tab, also how many elements each selector finds there. Read-only.", { { "source", "string", "The whole UserCSS file or user script.", true }, { "urls", "array", "Addresses to check." }, { "tab_ids", "array", "Open tabs to check, from list_tabs." } } },
        { "site_guide", ToolGroup::SiteRead, "Returns the guide for making themes and scripts in Superbird: the overview, or the full skill make-a-theme or make-a-script. Read it before you make one.", { { "topic", "string", "Which guide. Defaults to overview.", false, "overview|make-a-theme|make-a-script" } } },

        { "try_theme", ToolGroup::Site, "Tries a theme on the open tab without saving it: the whole UserCSS file as source. It must match the tab's address. It stays until end_try, Stop or about ten minutes pass. Only one try runs at a time.", { tab_id(), { "source", "string", "The whole UserCSS file.", true } } },
        { "try_script", ToolGroup::Site, "Tries a user script on the open tab without saving it: the whole script with its ==UserScript== header. It must match the tab's address, and the tab reloads so it runs from the start. Refused on a page with a password field. It stays until end_try, Stop or about ten minutes pass.", { tab_id(), { "source", "string", "The whole user script.", true } } },
        { "end_try", ToolGroup::Site, "Ends the try in progress. The tab reloads if a script was being tried.", {} },
        { "save_theme", ToolGroup::Site, "Saves a theme for the person, who can switch it off or restore a version in Themes and Scripts. It saves without asking. Give an id to replace the source of a theme that exists; the old source is kept as a version.", { { "source", "string", "The whole UserCSS file.", true }, { "id", "integer", "The theme to replace, from list_customizations. Leave out for a new one." } } },
        { "save_script", ToolGroup::Site, "Saves a user script for the person, who can switch it off or restore a version in Themes and Scripts. It saves without asking, so it names each site with @match, such as https://example.com/* (refused: @include, regular expressions, *://*/*, *://*.co.uk/*), and has no @require. Give an id to replace a script an AI made; the old source is kept as a version. A script the person made or last changed is not replaced.", { { "source", "string", "The whole user script.", true }, { "id", "integer", "The script to replace, from list_customizations. Leave out for a new one." } } },
        { "offer_theme_options", ToolGroup::Site, "Shows the person versions of a theme to compare, as cards in Superbird's AI pane: pointing at a card shows that version on the open tab, and clicking one saves it as their theme by the rules of save_theme. Nothing is saved until they click, and only the one they pick. Use it when the look is a matter of taste, such as dark mode. Offer 2 unless the person asks for more (at most 8). Each option is a whole UserCSS file that matches the tab; they may share one @name. After calling it, end your turn: the person's pick comes back as their next message, as the option's number (from 1, in the order of options) and the saved theme's id. Only for agents running in the AI pane.", { tab_id(), { "options", "array", "The whole UserCSS file of each option, in the order the cards show.", true }, { "labels", "array", "A short name for each card, in the same order, such as Soft dark and True black. Defaults to each file's @name." }, { "id", "integer", "The theme the picked option replaces, from list_customizations. Leave out for a new one." } } },
        { "set_enabled", ToolGroup::Site, "Switches a theme on or off, or a script off. Only the person switches a script on, in Themes and Scripts. There is no way to delete one.", { { "id", "integer", "The id from list_customizations.", true }, { "enabled", "boolean", "On or off.", true } } },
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
            if (property.type == "array") {
                auto items = Json::object();
                items.set("type", Json::string("string"));
                entry.set("items", std::move(items));
            }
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
        annotations.set("readOnlyHint", Json::boolean(spec.group == ToolGroup::Read || spec.group == ToolGroup::SiteRead));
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
        else if (property.type == "array")
            fits = value->is_array() && std::all_of(value->items().begin(), value->items().end(), [](Json const& item) { return item.is_string(); });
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
