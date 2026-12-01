/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Base64.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/Time.h>
#include <LibURL/Parser.h>
#include <LibWebView/HistoryStore.h>
#include <LibWebView/SearchEngine.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BookmarkStore.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/SessionStore.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabModel.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabModule.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabPage.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabStore.h>
#if defined(SUPERBIRD_MODULE_WORKSPACES)
#    include <UI/Qt/Superbird/Modules/Workspaces/WorkspacesActions.h>
#endif
#include <UI/Qt/WebUIPage.h>

#include <QPointer>

#include <algorithm>
#include <string>

namespace Superbird {

// How much history the frequently visited sites are picked from: the pages visited most recently.
static constexpr size_t HISTORY_PAGES_FOR_TILES = 500;
static constexpr size_t RECENTLY_CLOSED_LIMIT = 5;
static constexpr size_t REMOTE_SUGGESTION_LIMIT = 6;
static constexpr size_t LOCAL_SUGGESTION_LIMIT = 4;
static constexpr size_t MAXIMUM_QUERY_LENGTH = 1024;
static constexpr size_t MAXIMUM_PINNED_SITES = NewTab::MAXIMUM_TILES;

static std::string to_std_string(StringView text)
{
    return std::string(text.characters_without_null_termination(), text.length());
}

static String to_string(std::string const& text)
{
    return String::from_utf8(StringView { text.data(), text.size() }).release_value_but_fixme_should_propagate_errors();
}

static String base64_png(Optional<ByteBuffer> const& png)
{
    if (!png.has_value() || png->is_empty())
        return {};
    if (auto encoded = encode_base64(png->bytes()); !encoded.is_error())
        return encoded.release_value();
    return {};
}

static Optional<String> string_field(JsonValue const& data, StringView key)
{
    if (!data.is_object())
        return {};
    auto value = data.as_object().get_string(key);
    if (!value.has_value())
        return {};
    return String { *value };
}

// Only web pages can be pinned or opened from the page.
static Optional<URL::URL> web_url_field(JsonValue const& data, StringView key)
{
    auto text = string_field(data, key);
    if (!text.has_value())
        return {};
    auto url = URL::Parser::basic_parse(*text);
    if (!url.has_value() || (url->scheme() != "http"sv && url->scheme() != "https"sv))
        return {};
    return url;
}

void NewTabPage::register_page()
{
    Ladybird::Application::web_ui_pages().register_page("newtab"_string, "New Tab"_string, [](u64 web_ui_id, WebView::IsPrivate is_private) -> NonnullOwnPtr<Ladybird::WebUIPage> {
        return make<NewTabPage>(web_ui_id, is_private);
    });
}

NewTabPage::NewTabPage(u64 web_ui_id, WebView::IsPrivate is_private)
    : WebUIPage(web_ui_id)
    , m_is_private(is_private)
{
}

NewTabPage::~NewTabPage()
{
    if (m_cancel_suggestions)
        m_cancel_suggestions();
}

void NewTabPage::received_message(String const& name, JsonValue const& data)
{
    if (name == "load"sv)
        send_state();
    else if (name == "suggest"sv)
        send_suggestions(data);
    else if (name == "openInNewTab"sv)
        open_in_new_tab(data);
    else if (name == "pinSite"sv)
        pin_site(data);
    else if (name == "unpinSite"sv)
        unpin_site(data);
    else if (name == "movePinnedSite"sv)
        move_pinned_site(data);
    else if (name == "hideSite"sv)
        hide_site(data);
    else if (name == "showAllSites"sv) {
        NewTabStore::the().show_all_sites();
        send_state();
    } else if (name == "reopenClosed"sv)
        reopen_closed(data);
    else if (name == "switchWorkspace"sv)
        switch_workspace(data);
    else if (name == "openPasswords"sv)
        trigger_action("passwords.open"sv);
}

static JsonArray serialize_engines()
{
    JsonArray engines;
    auto append = [&](WebView::SearchEngine const& engine) {
        JsonObject object;
        object.set("name"sv, engine.name);
        object.set("queryUrl"sv, engine.query_url);
        object.set("hasSuggestions"sv, engine.suggestions_url.has_value());
        engines.must_append(move(object));
    };
    for (auto const& engine : WebView::builtin_search_engines())
        append(engine);
    for (auto const& engine : Ladybird::Application::settings().custom_search_engines())
        append(engine);
    return engines;
}

static JsonArray serialize_tiles()
{
    auto entries = Ladybird::Application::history_store().list_entries({}, 0, HISTORY_PAGES_FOR_TILES);

    std::vector<NewTab::HistoryPage> history;
    history.reserve(entries.size());
    for (size_t index = 0; index < entries.size(); ++index) {
        auto const& entry = entries[index];
        history.push_back({
            .url = to_std_string(entry.url),
            .title = entry.title.has_value() ? to_std_string(*entry.title) : std::string {},
            .decayed_visit_score = entry.decayed_visit_score,
            .decayed_direct_score = entry.decayed_direct_score,
            .score_updated_at_ms = entry.score_updated_at.milliseconds_since_epoch(),
            .last_visited_ms = entry.last_visited_time.milliseconds_since_epoch(),
            .visit_count = entry.visit_count,
            .favicon_index = entry.favicon_png.has_value() ? std::optional<size_t> { index } : std::nullopt,
        });
    }

    auto& store = NewTabStore::the();
    auto tiles = NewTab::rank_tiles(history, store.pinned_sites(), store.hidden_sites(), UnixDateTime::now().milliseconds_since_epoch());

    JsonArray serialized;
    for (auto const& tile : tiles) {
        JsonObject object;
        object.set("url"sv, to_string(tile.url));
        object.set("title"sv, to_string(tile.title));
        object.set("site"sv, to_string(tile.site));
        object.set("pinned"sv, tile.pinned);
        object.set("faviconBase64Png"sv, tile.favicon_index.has_value() ? base64_png(entries[*tile.favicon_index].favicon_png) : String {});
        serialized.must_append(move(object));
    }
    return serialized;
}

static JsonArray serialize_recently_closed()
{
    JsonArray serialized;
    auto& history = Ladybird::Application::history_store();
    for (auto const& unit : Ladybird::Application::session_store(WebView::IsPrivate::No).recently_closed_units(RECENTLY_CLOSED_LIMIT)) {
        auto entry = history.entry_for_url(unit.active_url);
        JsonObject object;
        object.set("id"sv, unit.id);
        object.set("url"sv, unit.active_url.serialize());
        object.set("title"sv, entry.has_value() && entry->title.has_value() ? *entry->title : unit.active_url.serialize());
        object.set("tabCount"sv, static_cast<i64>(unit.tab_count));
        object.set("wasWindow"sv, unit.was_window);
        object.set("closedAt"sv, unit.closed_at.milliseconds_since_epoch());
        object.set("faviconBase64Png"sv, entry.has_value() ? base64_png(entry->favicon_png) : String {});
        serialized.must_append(move(object));
    }
    return serialized;
}

// The workspaces of the window in front, as its Workspaces module publishes them on the action bus: a switch action
// per workspace, named after it, which is unavailable for the workspace the window shows.
static JsonObject serialize_workspaces()
{
    JsonObject workspaces;
    JsonArray others;
#if defined(SUPERBIRD_MODULE_WORKSPACES)
    static constexpr StringView switch_title_prefix = "Switch to Workspace: "sv;
    auto& registry = ModuleRegistry::the();
    if (registry.is_enabled(WORKSPACES_MODULE_ID)) {
        for (size_t slot = 0; slot < WORKSPACE_SWITCH_SLOTS; ++slot) {
            auto const* action = registry.action(workspace_switch_action_id(slot));
            if (!action || !action->title.starts_with(switch_title_prefix))
                continue;
            auto name = MUST(String::from_utf8(action->title.substring_view(switch_title_prefix.length())));
            if (!action->available()) {
                workspaces.set("current"sv, name);
                continue;
            }
            JsonObject workspace;
            workspace.set("slot"sv, static_cast<i64>(slot));
            workspace.set("name"sv, name);
            others.must_append(move(workspace));
        }
    }
#endif
    workspaces.set("others"sv, move(others));
    return workspaces;
}

static bool action_is_available(StringView module_id, StringView action_id)
{
    auto& registry = ModuleRegistry::the();
    if (!registry.is_enabled(module_id))
        return false;
    auto const* action = registry.action(action_id);
    return action && action->available();
}

void NewTabPage::send_state()
{
    auto is_private = m_is_private == WebView::IsPrivate::Yes;
    auto enabled = ModuleRegistry::the().is_enabled(NewTabModule::MODULE_ID);

    JsonObject state;
    state.set("enabled"sv, enabled);
    state.set("private"sv, is_private);
    if (!enabled) {
        send_message("state"_string, move(state));
        return;
    }

    auto const& settings = Ladybird::Application::settings();
    state.set("engines"sv, serialize_engines());
    if (auto const& engine = settings.search_engine_settings().engine; engine.has_value())
        state.set("defaultEngine"sv, engine->name);
    state.set("suggestions"sv, settings.search_engine_settings().suggestions && !is_private);

    auto option = [](StringView id) { return WindowHost::module_option_is_on(NewTabModule::MODULE_ID, id); };
    auto show_sites = option(NewTabModule::FREQUENT_SITES_OPTION) && !is_private;
    auto show_jump_to = option(NewTabModule::JUMP_TO_OPTION);
    auto show_pick_up = option(NewTabModule::PICK_UP_OPTION);
    state.set("showSites"sv, show_sites);
    state.set("showJumpTo"sv, show_jump_to);
    state.set("showPickUp"sv, show_pick_up);

    if (show_sites) {
        state.set("tiles"sv, serialize_tiles());
        state.set("hiddenSiteCount"sv, static_cast<i64>(NewTabStore::the().hidden_sites().size()));
    }
    if (show_jump_to)
        state.set("passwordsAvailable"sv, action_is_available("passwords"sv, "passwords.open"sv));
    if (show_pick_up) {
        if (!is_private)
            state.set("recentlyClosed"sv, serialize_recently_closed());
        state.set("workspaces"sv, serialize_workspaces());
    }

    send_message("state"_string, move(state));
}

static Vector<String> parse_remote_suggestions(StringView body)
{
    // OpenSearch suggestions: ["query", ["suggestion", ...], ...].
    Vector<String> suggestions;
    auto json = JsonValue::from_string(body);
    if (json.is_error() || !json.value().is_array())
        return suggestions;
    auto const& array = json.value().as_array();
    if (array.size() < 2 || !array.at(1).is_array())
        return suggestions;
    array.at(1).as_array().for_each([&](JsonValue const& value) {
        if (value.is_string() && suggestions.size() < REMOTE_SUGGESTION_LIMIT)
            suggestions.append(value.as_string());
    });
    return suggestions;
}

void NewTabPage::send_suggestions(JsonValue const& data)
{
    if (m_cancel_suggestions) {
        m_cancel_suggestions();
        m_cancel_suggestions = nullptr;
    }

    auto query = string_field(data, "query"sv).value_or(String {});
    auto engine_name = string_field(data, "engine"sv).value_or(String {});
    auto request_id = data.is_object() ? data.as_object().get_integer<i64>("requestId"sv).value_or(0) : 0;
    // NB: A query too long to look up still gets an answer, so the page drops the rows for the text before it.
    auto can_look_up = !query.is_empty() && query.bytes().size() <= MAXIMUM_QUERY_LENGTH;

    JsonArray local;
    if (m_is_private == WebView::IsPrivate::No && can_look_up) {
        for (auto const& entry : Ladybird::Application::history_store().autocomplete_entries(query, LOCAL_SUGGESTION_LIMIT)) {
            auto url = URL::Parser::basic_parse(entry.url);
            JsonObject object;
            object.set("url"sv, entry.url);
            object.set("title"sv, entry.title.value_or(entry.url));
            object.set("bookmarked"sv, url.has_value() && Ladybird::Application::bookmark_store().is_bookmarked(*url));
            object.set("faviconBase64Png"sv, base64_png(entry.favicon_png));
            local.must_append(move(object));
        }
    }

    auto reply = [this, request_id, query, engine_name](JsonArray local, Vector<String> const& remote) {
        JsonArray remote_array;
        for (auto const& suggestion : remote)
            remote_array.must_append(suggestion);
        JsonObject result;
        result.set("requestId"sv, request_id);
        result.set("query"sv, query);
        result.set("engine"sv, engine_name);
        result.set("local"sv, move(local));
        result.set("remote"sv, move(remote_array));
        send_message("suggestions"_string, move(result));
    };

    auto const& settings = Ladybird::Application::settings();
    auto engine = settings.find_search_engine_by_name(engine_name);
    auto wants_remote = settings.search_engine_settings().suggestions && m_is_private == WebView::IsPrivate::No;
    if (!can_look_up || !wants_remote || !engine.has_value() || !engine->suggestions_url.has_value()) {
        reply(move(local), {});
        return;
    }

    // NB: Canceling the request, which a newer query or closing the page does, means this is never called after.
    m_cancel_suggestions = Ladybird::Application::the().fetch_remote_suggestions(*engine, query, m_is_private,
        [this, reply = move(reply), local = move(local)](WebView::AutocompleteHost::RemoteResponse response) mutable {
            m_cancel_suggestions = nullptr;
            Vector<String> remote;
            if (!response.had_network_error && (!response.response_code.has_value() || *response.response_code < 400))
                remote = parse_remote_suggestions(StringView { response.body.bytes() });
            reply(move(local), remote);
        });
}

void NewTabPage::open_in_new_tab(JsonValue const& data)
{
    auto url = string_field(data, "url"sv);
    if (!url.has_value())
        return;
    auto parsed = URL::Parser::basic_parse(*url);
    if (!parsed.has_value())
        return;
    if (auto const& scheme = parsed->scheme(); scheme != "http"sv && scheme != "https"sv && scheme != "about"sv && scheme != "file"sv)
        return;
    if (auto* window = Ladybird::Application::the().active_window_if_any())
        window->new_tab_from_url(*parsed, Web::HTML::ActivateTab::No, Ladybird::BrowserWindow::TabLocation::after_current_tab());
}

void NewTabPage::pin_site(JsonValue const& data)
{
    auto url = web_url_field(data, "url"sv);
    if (!url.has_value() || m_is_private == WebView::IsPrivate::Yes)
        return;
    auto title = string_field(data, "title"sv).value_or(String {});
    if (title.bytes().size() > NewTabStore::MAXIMUM_TITLE_BYTES)
        title = {};

    auto& store = NewTabStore::the();
    auto pinned = store.pinned_sites();
    auto serialized = url->serialize();
    auto url_text = to_std_string(serialized);
    if (url_text.size() > NewTabStore::MAXIMUM_URL_BYTES)
        return;
    for (auto const& pin : pinned) {
        if (pin.url == url_text)
            return;
    }
    if (pinned.size() >= MAXIMUM_PINNED_SITES)
        return;
    pinned.push_back({ .url = url_text, .title = to_std_string(title) });
    store.set_pinned_sites(move(pinned));
    send_state();
}

void NewTabPage::unpin_site(JsonValue const& data)
{
    auto url = string_field(data, "url"sv);
    if (!url.has_value())
        return;
    auto url_text = to_std_string(*url);

    auto& store = NewTabStore::the();
    auto pinned = store.pinned_sites();
    std::erase_if(pinned, [&](auto const& pin) { return pin.url == url_text; });
    store.set_pinned_sites(move(pinned));
    send_state();
}

void NewTabPage::move_pinned_site(JsonValue const& data)
{
    auto url = string_field(data, "url"sv);
    auto index = data.is_object() ? data.as_object().get_integer<i64>("index"sv) : Optional<i64> {};
    if (!url.has_value() || !index.has_value() || *index < 0)
        return;
    auto url_text = to_std_string(*url);

    auto& store = NewTabStore::the();
    auto pinned = store.pinned_sites();
    auto it = std::find_if(pinned.begin(), pinned.end(), [&](auto const& pin) { return pin.url == url_text; });
    if (it == pinned.end())
        return;
    auto pin = *it;
    pinned.erase(it);
    auto target = std::min(static_cast<size_t>(*index), pinned.size());
    pinned.insert(pinned.begin() + static_cast<ptrdiff_t>(target), move(pin));
    store.set_pinned_sites(move(pinned));
    send_state();
}

void NewTabPage::hide_site(JsonValue const& data)
{
    auto url = string_field(data, "url"sv);
    if (!url.has_value())
        return;
    auto url_text = to_std_string(*url);
    auto site = NewTab::site_for_url(url_text);
    if (!site.has_value())
        return;

    auto& store = NewTabStore::the();
    auto pinned = store.pinned_sites();
    if (std::erase_if(pinned, [&](auto const& pin) { return pin.url == url_text; }) > 0)
        store.set_pinned_sites(move(pinned));
    store.hide_site(*site);
    send_state();
}

void NewTabPage::reopen_closed(JsonValue const& data)
{
    auto id = data.is_object() ? data.as_object().get_integer<i64>("id"sv) : Optional<i64> {};
    if (!id.has_value() || m_is_private == WebView::IsPrivate::Yes || !consume_user_activation())
        return;
    auto& application = Ladybird::Application::the();
    auto* window = application.active_window_if_any();

    // The New Tab the user clicked in gives way to the tab it brings back, as long as it has nothing to go back to.
    // NB: Closing it leaves no trace in Recently closed, which keeps no New Tab pages. It closes after the reopen, so
    //     that the window never runs out of tabs, and this page is gone once it does.
    QPointer<Ladybird::Tab> page_tab = window ? window->current_tab() : nullptr;
    auto replace_page_tab = page_tab && !page_tab->is_pinned() && !page_tab->view().can_navigate_back()
        && page_tab->url() == Ladybird::Application::settings().new_tab_page_url();

    application.reopen_recently_closed_tab(window, Ladybird::SessionWindowId { *id });
    if (replace_page_tab && page_tab && window->tab_count() > 1)
        page_tab->request_close();
}

void NewTabPage::switch_workspace([[maybe_unused]] JsonValue const& data)
{
#if defined(SUPERBIRD_MODULE_WORKSPACES)
    auto slot = data.is_object() ? data.as_object().get_integer<i64>("slot"sv) : Optional<i64> {};
    if (!slot.has_value() || *slot < 0 || static_cast<size_t>(*slot) >= WORKSPACE_SWITCH_SLOTS)
        return;
    trigger_action(workspace_switch_action_id(static_cast<size_t>(*slot)));
#endif
}

void NewTabPage::trigger_action(StringView action_id)
{
    // NB: Only something the user clicked on the page leads to a command.
    if (!consume_user_activation())
        return;
    auto const* action = ModuleRegistry::the().action(action_id);
    if (!action || !action->available() || !action->trigger)
        return;
    action->trigger();
}

}
