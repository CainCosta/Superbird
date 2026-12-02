/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Base64.h>
#include <memory>
#include <AK/HashMap.h>
#include <AK/kmalloc.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/Time.h>
#include <Hub/ConnectionFromUI.h>
#include <Hub/SuperbirdDevTools.h>
#include <Hub/View.h>
#include <LibCore/EventLoop.h>
#include <LibCore/Timer.h>
#include <LibGfx/ImageFormats/PNGWriter.h>
#include <LibHTTP/Cookie/Cookie.h>
#include <LibRequests/NetworkError.h>
#include <LibRequests/RequestTimingInfo.h>
#include <LibURL/Parser.h>
#include <LibWebCommon/StorageAPI/StorageEndpoint.h>
#include <LibWebCommon/WebView/ConsoleOutput.h>
#include <LibWebCommon/WebView/Debugger.h>
#include <LibWebView/BrowsingSession.h>
#include <LibWebView/CookieJar.h>

namespace Hub {

// What goes to the UI is cut here, so a page cannot fill the connection: the start of a text body, and a picture no
// larger than this once encoded.
static constexpr size_t MAX_BODY_BYTES_SENT = 16 * 1024;
static constexpr size_t MAX_SCREENSHOT_PNG_BYTES = 24 * 1024 * 1024;
static constexpr size_t MAX_VALUE_BYTES = 64 * 1024;
// Storage requests are answered through the view's map of them, which DevTools uses too, so ours start far above its.
static u64 s_next_storage_request_id = 1ull << 62;

static void reply(u64 view_id, u64 request_id, JsonObject const& answer)
{
    if (auto* ui = ConnectionFromUI::the())
        ui->async_view_superbird_devtools_reply(view_id, request_id, answer.serialized());
}

static void reply_error(u64 view_id, u64 request_id, StringView error)
{
    JsonObject answer;
    answer.set("error"sv, error);
    reply(view_id, request_id, answer);
}

static void send_event(u64 view_id, JsonObject const& event)
{
    if (auto* ui = ConnectionFromUI::the())
        ui->async_view_superbird_devtools_events(view_id, event.serialized());
}

static String capped(StringView text, size_t limit)
{
    if (text.length() <= limit)
        return String::from_utf8_with_replacement_character(text);
    auto end = limit;
    while (end > 0 && (static_cast<u8>(text[end]) & 0xC0) == 0x80)
        --end;
    return String::from_utf8_with_replacement_character(text.substring_view(0, end));
}

static JsonArray headers_json(Vector<HTTP::Header> const& headers)
{
    JsonArray array;
    for (auto const& header : headers) {
        JsonArray pair;
        pair.must_append(capped(header.name, 256));
        pair.must_append(capped(header.value, 2048));
        array.must_append(move(pair));
    }
    return array;
}

static StringView level_name(JS::ConsoleLogLevel level)
{
    switch (level) {
    case JS::ConsoleLogLevel::Error:
    case JS::ConsoleLogLevel::Assert:
        return "error"sv;
    case JS::ConsoleLogLevel::Warn:
        return "warn"sv;
    case JS::ConsoleLogLevel::Info:
        return "info"sv;
    case JS::ConsoleLogLevel::Debug:
        return "debug"sv;
    case JS::ConsoleLogLevel::Trace:
        return "trace"sv;
    default:
        return "log"sv;
    }
}

static String frame_text(Optional<WebView::StackFrame> const& frame)
{
    if (!frame.has_value() || !frame->file.has_value())
        return {};
    if (frame->line.has_value())
        return MUST(String::formatted("{}:{}", *frame->file, *frame->line));
    return *frame->file;
}

static Optional<JsonObject> console_event(WebView::ConsoleOutput const& output)
{
    JsonObject event;
    event.set("kind"sv, "console"sv);
    event.set("time"sv, output.timestamp.milliseconds_since_epoch());
    auto handled = output.output.visit(
        [&](WebView::ConsoleLog const& log) {
            StringBuilder text;
            for (size_t index = 0; index < log.arguments.size(); ++index) {
                if (index > 0)
                    text.append(' ');
                auto const& argument = log.arguments[index];
                if (argument.is_string())
                    text.append(argument.as_string());
                else
                    text.append(argument.serialized());
                if (text.length() > MAX_VALUE_BYTES)
                    break;
            }
            event.set("level"sv, level_name(log.level));
            event.set("text"sv, capped(text.string_view(), 8192));
            event.set("source"sv, frame_text(log.location));
            return true;
        },
        [&](WebView::ConsoleError const& error) {
            event.set("level"sv, "exception"sv);
            event.set("text"sv, capped(MUST(String::formatted("{}{}{}{}", error.name, error.name.is_empty() ? "" : ": ", error.message, error.inside_promise ? " (in a promise)" : "")), 8192));
            event.set("source"sv, error.trace.is_empty() ? String {} : frame_text(error.trace.first()));
            return true;
        },
        [&](WebView::ConsoleTrace const& trace) {
            event.set("level"sv, "trace"sv);
            event.set("text"sv, capped(trace.label, 8192));
            event.set("source"sv, trace.stack.is_empty() ? String {} : frame_text(trace.stack.first()));
            return true;
        },
        [&](WebView::ConsoleGroupEnd const&) { return false; });
    if (!handled)
        return {};
    return event;
}

static bool is_text_type(StringView content_type)
{
    auto type = content_type.find(';').map([&](size_t at) { return content_type.substring_view(0, at); }).value_or(content_type).trim_whitespace();
    return type.starts_with("text/"sv, CaseSensitivity::CaseInsensitive) || type.ends_with("+json"sv, CaseSensitivity::CaseInsensitive)
        || type.ends_with("+xml"sv, CaseSensitivity::CaseInsensitive) || type.equals_ignoring_ascii_case("application/json"sv)
        || type.equals_ignoring_ascii_case("application/javascript"sv) || type.equals_ignoring_ascii_case("application/xml"sv)
        || type.equals_ignoring_ascii_case("application/x-www-form-urlencoded"sv);
}

struct Watch {
    AK_ALLOC_WITH_KMALLOC;

    // The text bodies the UI still takes, with what it has had of each.
    HashMap<u64, size_t> text_bodies;
    // The JavaScript run for the AI that waits for its answer, and when it gives up.
    u64 evaluation { 0 };
    RefPtr<Core::Timer> evaluation_timer;
};

static HashMap<u64, NonnullOwnPtr<Watch>>& watches()
{
    static HashMap<u64, NonnullOwnPtr<Watch>> watches;
    return watches;
}

static Watch& state_of(u64 view_id)
{
    return *watches().ensure(view_id, [] { return make<Watch>(); });
}

static void watch(View& view, u64 view_id)
{
    if (view.superbird_is_watching_page())
        return;
    state_of(view_id);
    view.on_superbird_console_message = [view_id](WebView::ConsoleOutput const& output) {
        if (auto event = console_event(output); event.has_value())
            send_event(view_id, *event);
    };
    // NB: A request's body is never sent on: it is where a sign-in form puts the password.
    view.on_superbird_network_request_started = [view_id](u64 request_id, URL::URL const& url, ByteString const& method, Vector<HTTP::Header> const& headers, ReadonlyBytes, Optional<String> const& initiator, bool is_navigation) {
        JsonObject event;
        event.set("kind"sv, "request"sv);
        event.set("id"sv, request_id);
        event.set("url"sv, capped(url.serialize(), 4096));
        event.set("method"sv, capped(method, 32));
        event.set("initiator"sv, is_navigation ? "navigation"_string : initiator.value_or({}));
        event.set("headers"sv, headers_json(headers));
        event.set("time"sv, UnixDateTime::now().milliseconds_since_epoch());
        send_event(view_id, event);
    };
    view.on_superbird_network_response_headers_received = [view_id](u64 request_id, u32 status, Optional<String> const&, Vector<HTTP::Header> const& headers, Requests::CacheState) {
        if (auto it = watches().find(view_id); it != watches().end()) {
            for (auto const& header : headers) {
                if (header.name.equals_ignoring_ascii_case("content-type"sv) && is_text_type(header.value))
                    it->value->text_bodies.set(request_id, 0);
            }
        }
        JsonObject event;
        event.set("kind"sv, "response"sv);
        event.set("id"sv, request_id);
        event.set("status"sv, status);
        event.set("headers"sv, headers_json(headers));
        send_event(view_id, event);
    };
    view.on_superbird_network_response_body_received = [view_id](u64 request_id, ReadonlyBytes chunk) {
        auto it = watches().find(view_id);
        if (it == watches().end())
            return;
        auto sent = it->value->text_bodies.get(request_id);
        if (!sent.has_value() || *sent >= MAX_BODY_BYTES_SENT)
            return;
        auto part = chunk.slice(0, min(chunk.size(), MAX_BODY_BYTES_SENT - *sent));
        it->value->text_bodies.set(request_id, *sent + part.size());
        JsonObject event;
        event.set("kind"sv, "body"sv);
        event.set("id"sv, request_id);
        event.set("chunk"sv, capped(StringView { part }, MAX_BODY_BYTES_SENT));
        send_event(view_id, event);
    };
    view.on_superbird_network_request_finished = [view_id](u64 request_id, u64 body_size, Requests::RequestTimingInfo const& timing, Optional<Requests::NetworkError> const& error) {
        if (auto it = watches().find(view_id); it != watches().end())
            it->value->text_bodies.remove(request_id);
        JsonObject event;
        event.set("kind"sv, "finished"sv);
        event.set("id"sv, request_id);
        event.set("size"sv, body_size);
        if (timing.response_end_microseconds > 0 && timing.request_start_microseconds > 0)
            event.set("duration_ms"sv, static_cast<double>(timing.response_end_microseconds - timing.request_start_microseconds) / 1000.0);
        if (error.has_value())
            event.set("failure"sv, Requests::network_error_to_string(*error));
        send_event(view_id, event);
    };
    view.superbird_watch_page();
}

static JsonObject value_json(WebView::DebuggerValue const& value)
{
    JsonObject answer;
    switch (value.type) {
    case WebView::DebuggerValueType::Undefined:
        answer.set("type"sv, "undefined"sv);
        break;
    case WebView::DebuggerValueType::Null:
        answer.set("type"sv, "null"sv);
        break;
    case WebView::DebuggerValueType::Boolean:
        answer.set("type"sv, "boolean"sv);
        answer.set("text"sv, value.boolean_value ? "true"sv : "false"sv);
        break;
    case WebView::DebuggerValueType::Number:
        answer.set("type"sv, "number"sv);
        answer.set("text"sv, MUST(String::formatted("{}", value.number_value)));
        break;
    case WebView::DebuggerValueType::String:
    case WebView::DebuggerValueType::BigInt: {
        answer.set("type"sv, value.type == WebView::DebuggerValueType::String ? "string"sv : "bigint"sv);
        auto text = value.text.to_utf8();
        answer.set("text"sv, capped(text, MAX_VALUE_BYTES));
        break;
    }
    case WebView::DebuggerValueType::Object:
        answer.set("type"sv, "object"sv);
        answer.set("class"sv, value.object_class);
        answer.set("preview"sv, capped(value.grip_fields.serialized(), MAX_VALUE_BYTES));
        break;
    case WebView::DebuggerValueType::Uninitialized:
        answer.set("type"sv, "uninitialized"sv);
        break;
    }
    return answer;
}

static StringView same_site_name(HTTP::Cookie::SameSite same_site)
{
    switch (same_site) {
    case HTTP::Cookie::SameSite::None:
        return "None"sv;
    case HTTP::Cookie::SameSite::Strict:
        return "Strict"sv;
    case HTTP::Cookie::SameSite::Lax:
        return "Lax"sv;
    default:
        return ""sv;
    }
}

void handle_superbird_devtools_request(View& view, u64 view_id, u64 request_id, String const& request_json)
{
    auto parsed = JsonValue::from_string(request_json);
    if (parsed.is_error() || !parsed.value().is_object()) {
        reply_error(view_id, request_id, "bad request"sv);
        return;
    }
    auto const& request = parsed.value().as_object();
    auto op = request.get_string("op"sv).value_or({});

    if (op == "watch"sv) {
        watch(view, view_id);
        reply(view_id, request_id, JsonObject {});
        return;
    }

    if (op == "unwatch"sv) {
        view.superbird_unwatch_page();
        if (auto it = watches().find(view_id); it != watches().end()) {
            if (it->value->evaluation_timer)
                it->value->evaluation_timer->stop();
            watches().remove(it);
        }
        reply(view_id, request_id, JsonObject {});
        return;
    }

    if (op == "evaluate"sv) {
        auto code = request.get_string("code"sv).value_or({});
        // NB: The view answers console input through one callback, which DevTools sets too; it is put back after.
        // NB: The view answers console input through one callback. DevTools sets it while it waits for an answer, and
        //     the AI never takes it from DevTools: it waits its turn instead.
        if (view.on_received_js_console_result) {
            reply_error(view_id, request_id, "DevTools or another call is running JavaScript in this tab; try again in a moment."sv);
            return;
        }
        auto& state = state_of(view_id);
        auto evaluation = ++state.evaluation;
        view.on_received_js_console_result = [&view, view_id, request_id, evaluation](WebView::DebuggerValue result) {
            if (auto it = watches().find(view_id); it != watches().end() && it->value->evaluation == evaluation) {
                if (it->value->evaluation_timer)
                    it->value->evaluation_timer->stop();
                it->value->evaluation = 0;
            }
            reply(view_id, request_id, value_json(result));
            // NB: Cleared from inside, which waits for this callback to return.
            view.on_received_js_console_result = nullptr;
        };
        // A page that never answers gives the callback back, so DevTools and the next call can use it.
        state.evaluation_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(10'000), [view_id, request_id, evaluation] {
            auto it = watches().find(view_id);
            if (it == watches().end() || it->value->evaluation != evaluation)
                return;
            it->value->evaluation = 0;
            if (auto view = WebView::ViewImplementation::find_view_by_id(view_id); view.has_value())
                view->on_received_js_console_result = nullptr;
            reply_error(view_id, request_id, "The page did not answer in time."sv);
        });
        state.evaluation_timer->start();
        view.js_console_input(code);
        return;
    }

    if (op == "cookies"sv) {
        auto url = URL::Parser::basic_parse(request.get_string("url"sv).value_or({}));
        if (!url.has_value()) {
            reply_error(view_id, request_id, "bad url"sv);
            return;
        }
        JsonArray cookies;
        for (auto const& cookie : view.session().cookie_jar->get_all_cookies_webdriver(*url)) {
            JsonObject entry;
            entry.set("name"sv, cookie.name);
            // NB: An HttpOnly cookie's value never leaves the Hub: the page's own script cannot read it either.
            entry.set("value"sv, cookie.http_only ? String {} : capped(cookie.value, 4096));
            entry.set("domain"sv, cookie.domain);
            entry.set("path"sv, cookie.path);
            entry.set("http_only"sv, cookie.http_only);
            entry.set("secure"sv, cookie.secure);
            entry.set("same_site"sv, same_site_name(cookie.same_site));
            if (cookie.persistent)
                entry.set("expires"sv, cookie.expiry_time.seconds_since_epoch());
            cookies.must_append(move(entry));
        }
        JsonObject answer;
        answer.set("cookies"sv, move(cookies));
        reply(view_id, request_id, answer);
        return;
    }

    if (op == "storage"sv) {
        auto kind = request.get_string("kind"sv).value_or("local"_string);
        if (kind == "indexeddb"sv) {
            view.inspect_indexed_database_storage([view_id, request_id](ErrorOr<JsonObject> result) {
                if (result.is_error()) {
                    reply_error(view_id, request_id, "The page's IndexedDB could not be read."sv);
                    return;
                }
                JsonObject answer;
                answer.set("indexeddb"sv, capped(result.value().serialized(), MAX_VALUE_BYTES));
                reply(view_id, request_id, answer);
            });
            return;
        }
        auto storage_request_id = s_next_storage_request_id++;
        view.on_received_storage_items.set(storage_request_id, [view_id, request_id](ErrorOr<Vector<DevTools::DevToolsDelegate::StorageItem>> items) {
            if (items.is_error()) {
                reply_error(view_id, request_id, "The page's storage could not be read."sv);
                return;
            }
            JsonArray array;
            for (auto const& item : items.value()) {
                JsonArray pair;
                pair.must_append(capped(item.name, 1024));
                pair.must_append(capped(item.value, 1024));
                array.must_append(move(pair));
            }
            JsonObject answer;
            answer.set("items"sv, move(array));
            reply(view_id, request_id, answer);
        });
        view.inspect_storage(kind == "session"sv ? Web::StorageAPI::StorageEndpointType::SessionStorage : Web::StorageAPI::StorageEndpointType::LocalStorage, storage_request_id);
        return;
    }

    if (op == "document_screenshot"sv) {
        auto started = view.superbird_take_document_screenshot([view_id, request_id](Optional<Gfx::ShareableBitmap> screenshot) {
            auto const* bitmap = screenshot.has_value() && screenshot->is_valid() ? screenshot->bitmap() : nullptr;
            if (!bitmap) {
                reply_error(view_id, request_id, "The page has nothing to show yet."sv);
                return;
            }
            auto png = Gfx::PNGWriter::encode(*bitmap);
            if (png.is_error() || png.value().size() > MAX_SCREENSHOT_PNG_BYTES) {
                reply_error(view_id, request_id, "The whole page is too large for one picture; take screenshots of parts of it instead."sv);
                return;
            }
            JsonObject answer;
            answer.set("png"sv, MUST(encode_base64(png.value().bytes())));
            reply(view_id, request_id, answer);
        });
        if (!started)
            reply_error(view_id, request_id, "Another screenshot of this tab is being taken; try again in a moment."sv);
        return;
    }

    if (op == "suppress_context_menus"sv) {
        auto milliseconds = request.get_integer<i64>("ms"sv).value_or(1000);
        view.superbird_suppress_context_menus_until(MonotonicTime::now_coarse() + AK::Duration::from_milliseconds(clamp<i64>(milliseconds, 0, 5000)));
        reply(view_id, request_id, JsonObject {});
        return;
    }

    reply_error(view_id, request_id, "unknown request"sv);
}

}
