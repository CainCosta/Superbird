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
    // The JavaScript run for the AI that waits for its answer, and when it gives up. After it gives up, the callback
    // stays to take the late answer, so it is never taken for the next run's, until that comes or a while passes.
    u64 evaluation { 0 };
    RefPtr<Core::Timer> evaluation_timer;
    bool swallowing { false };
    RefPtr<Core::Timer> swallow_timer;

    // The debugger, while the AI has it attached: where the page is paused, if it is, and the frames of that pause.
    bool debugger_attached { false };
    Optional<JsonObject> pause;
    Vector<u64> frame_ids;
    RefPtr<Core::Timer> auto_resume_timer;
};

// A page the AI paused and forgot is let go after this long, so a person's tab is never left frozen.
static constexpr i64 AUTO_RESUME_MS = 60'000;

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

static StringView pause_reason_name(WebView::DebuggerPauseReason reason)
{
    switch (reason) {
    case WebView::DebuggerPauseReason::Breakpoint:
        return "breakpoint"sv;
    case WebView::DebuggerPauseReason::BreakpointConditionThrown:
        return "breakpoint condition threw"sv;
    case WebView::DebuggerPauseReason::DebuggerStatement:
        return "debugger statement"sv;
    case WebView::DebuggerPauseReason::Entry:
        return "entry"sv;
    case WebView::DebuggerPauseReason::Exception:
        return "exception"sv;
    case WebView::DebuggerPauseReason::ResumeLimit:
        return "step"sv;
    }
    return "paused"sv;
}


// Lets go of the debugger when the AI is done with it: a page it paused runs on, and the debugger is detached unless
// DevTools, whose it is then, is connected.
static void release_debugger(View& view, Watch& state)
{
    if (!state.debugger_attached)
        return;
    if (state.pause.has_value())
        view.resume_debugger(WebView::DebuggerResumeMode::Continue);
    if (state.auto_resume_timer)
        state.auto_resume_timer->stop();
    state.pause.clear();
    state.frame_ids.clear();
    state.debugger_attached = false;
    if (!view.superbird_devtools_connected())
        view.detach_debugger();
}

static void attach_debugger(View& view, u64 view_id)
{
    auto& state = state_of(view_id);
    if (state.debugger_attached)
        return;
    state.debugger_attached = true;
    view.attach_debugger(
        [view_id](WebView::DebuggerPause pause) {
            auto it = watches().find(view_id);
            if (it == watches().end() || !it->value->debugger_attached) {
                // NB: The AI is done with this tab: never leave it paused.
                if (auto view = WebView::ViewImplementation::find_view_by_id(view_id); view.has_value()) {
                    view->resume_debugger(WebView::DebuggerResumeMode::Continue);
                    if (!view->superbird_devtools_connected())
                        view->detach_debugger();
                }
                return;
            }
            auto& state = *it->value;
            JsonObject json;
            json.set("reason"sv, pause_reason_name(pause.reason));
            if (pause.reason_message.has_value())
                json.set("message"sv, capped(pause.reason_message->to_utf8(), 2048));
            if (pause.exception.has_value())
                json.set("exception"sv, value_json(*pause.exception));
            JsonArray frames;
            state.frame_ids.clear();
            for (size_t index = 0; index < pause.frames.size() && index < 20; ++index) {
                auto const& frame = pause.frames[index];
                state.frame_ids.append(frame.id);
                JsonObject entry;
                entry.set("name"sv, capped(frame.display_name.to_utf8(), 256));
                entry.set("url"sv, capped(frame.location.source.display_url.to_utf8(), 2048));
                entry.set("line"sv, frame.location.line);
                entry.set("column"sv, frame.location.column);
                frames.must_append(move(entry));
            }
            json.set("frames"sv, move(frames));
            state.pause = move(json);
            // NB: Let go of a page the AI forgot, so it never stays frozen.
            state.auto_resume_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(AUTO_RESUME_MS), [view_id] {
                auto it = watches().find(view_id);
                if (auto view = WebView::ViewImplementation::find_view_by_id(view_id); view.has_value() && it != watches().end() && it->value->pause.has_value())
                    view->resume_debugger(WebView::DebuggerResumeMode::Continue);
            });
            state.auto_resume_timer->start();
            JsonObject event;
            event.set("kind"sv, "paused"sv);
            send_event(view_id, event);
        },
        [view_id] {
            if (auto it = watches().find(view_id); it != watches().end()) {
                it->value->pause.clear();
                it->value->frame_ids.clear();
                if (it->value->auto_resume_timer)
                    it->value->auto_resume_timer->stop();
            }
        });
    // NB: Only the AI's own breakpoints pause the page; a page's debugger statements and exceptions do not.
    WebView::DebuggerConfiguration configuration;
    configuration.should_pause_on_debugger_statement = false;
    configuration.pause_on_exceptions = false;
    view.configure_debugger(configuration);
}

static void handle_debugger_request(View& view, u64 view_id, u64 request_id, StringView op, JsonObject const& request)
{
    if (view.superbird_devtools_connected()) {
        reply_error(view_id, request_id, "DevTools is open on this tab, and its debugger is the person's; close DevTools to use the debugger tools."sv);
        return;
    }
    auto& state = state_of(view_id);
    if (op == "debugger_detach"sv) {
        release_debugger(view, state);
        reply(view_id, request_id, JsonObject {});
        return;
    }
    // NB: DevTools may have attached its own debugger and detached it since, which leaves the AI's off too.
    if (state.debugger_attached && !view.on_debugger_paused) {
        state.debugger_attached = false;
        state.pause.clear();
        state.frame_ids.clear();
        if (state.auto_resume_timer)
            state.auto_resume_timer->stop();
    }
    // NB: Only a breakpoint attaches the debugger; asking how the tab stands does not.
    if (op == "set_breakpoint"sv)
        attach_debugger(view, view_id);
    if (!state.debugger_attached) {
        if (op == "debugger_status"sv) {
            JsonObject answer;
            answer.set("paused"sv, false);
            reply(view_id, request_id, answer);
        } else {
            reply_error(view_id, request_id, "The debugger is not on this tab; set a breakpoint first."sv);
        }
        return;
    }

    if (op == "set_breakpoint"sv || op == "remove_breakpoint"sv) {
        WebView::DebuggerBreakpointLocation location;
        location.filename = Utf16String::from_utf8(request.get_string("url"sv).value_or({}));
        location.line = static_cast<u32>(request.get_integer<i64>("line"sv).value_or(1));
        if (auto column = request.get_integer<i64>("column"sv); column.has_value())
            location.column = static_cast<u32>(*column);
        auto done = [view_id, request_id](ErrorOr<void> result) {
            if (result.is_error()) {
                reply_error(view_id, request_id, MUST(String::formatted("{}", result.error())));
                return;
            }
            reply(view_id, request_id, JsonObject {});
        };
        if (op == "remove_breakpoint"sv) {
            view.remove_debugger_breakpoint(location, move(done));
            return;
        }
        // NB: No condition: it would be the AI's JavaScript run in the page whenever the line runs, on whatever page.
        view.set_debugger_breakpoint(location, WebView::DebuggerBreakpointOptions {}, move(done));
        return;
    }

    if (op == "debugger_status"sv) {
        JsonObject answer;
        answer.set("paused"sv, state.pause.has_value());
        if (state.pause.has_value())
            answer.set("pause"sv, *state.pause);
        reply(view_id, request_id, answer);
        return;
    }

    if (op == "resume"sv) {
        if (!state.pause.has_value()) {
            reply_error(view_id, request_id, "The page is not paused."sv);
            return;
        }
        auto how = request.get_string("mode"sv).value_or("continue"_string);
        auto mode = how == "into"sv ? WebView::DebuggerResumeMode::StepInto
            : how == "over"sv       ? WebView::DebuggerResumeMode::StepOver
            : how == "out"sv        ? WebView::DebuggerResumeMode::StepOut
                                    : WebView::DebuggerResumeMode::Continue;
        state.pause.clear();
        view.resume_debugger(mode);
        reply(view_id, request_id, JsonObject {});
        return;
    }

    if (op == "scope"sv) {
        auto index = static_cast<size_t>(request.get_integer<i64>("frame"sv).value_or(0));
        if (!state.pause.has_value() || index >= state.frame_ids.size()) {
            reply_error(view_id, request_id, state.pause.has_value() ? "There is no frame with that number."sv : "The page is not paused."sv);
            return;
        }
        view.retrieve_debugger_environments(state.frame_ids[index], [view_id, request_id](ErrorOr<Vector<WebView::DebuggerEnvironment>> environments) {
            if (environments.is_error()) {
                reply_error(view_id, request_id, "The scopes could not be read."sv);
                return;
            }
            JsonArray list;
            for (auto const& environment : environments.value()) {
                JsonObject entry;
                entry.set("type"sv, environment.type == WebView::DebuggerEnvironmentType::Function ? "function"sv : environment.type == WebView::DebuggerEnvironmentType::Block ? "block"sv : "object"sv);
                if (environment.function_name.has_value())
                    entry.set("function"sv, capped(environment.function_name->to_utf8(), 256));
                JsonArray bindings;
                // NB: The global object's scope holds everything a page defines; its first names say enough.
                for (size_t index = 0; index < environment.bindings.size() && index < 60; ++index) {
                    auto const& binding = environment.bindings[index];
                    JsonObject pair;
                    pair.set("name"sv, capped(binding.name.to_utf8(), 256));
                    auto value = value_json(binding.value);
                    pair.set("value"sv, capped(value.serialized(), 2048));
                    bindings.must_append(move(pair));
                }
                if (environment.bindings.size() > 60)
                    entry.set("more"sv, environment.bindings.size() - 60);
                entry.set("bindings"sv, move(bindings));
                list.must_append(move(entry));
            }
            JsonObject answer;
            answer.set("scopes"sv, move(list));
            reply(view_id, request_id, answer);
        });
        return;
    }

    reply_error(view_id, request_id, "unknown debugger request"sv);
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
            // NB: A run that is still waiting, or a late answer still awaited, gives the callback back.
            if (it->value->evaluation != 0 || it->value->swallowing)
                view.on_received_js_console_result = nullptr;
            if (it->value->swallow_timer)
                it->value->swallow_timer->stop();
            release_debugger(view, *it->value);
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
        // NB: Whatever took the slot since (DevTools) also ended any wait for a late answer.
        state.swallowing = false;
        if (state.swallow_timer)
            state.swallow_timer->stop();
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
            reply_error(view_id, request_id, "The page did not answer in time."sv);
            auto view = WebView::ViewImplementation::find_view_by_id(view_id);
            if (!view.has_value())
                return;
            // NB: The late answer, if it comes, is dropped here; until then a new run waits its turn, for 30 s at most.
            it->value->swallowing = true;
            view->on_received_js_console_result = [view_id](WebView::DebuggerValue) {
                if (auto it = watches().find(view_id); it != watches().end())
                    it->value->swallowing = false;
                if (auto view = WebView::ViewImplementation::find_view_by_id(view_id); view.has_value())
                    view->on_received_js_console_result = nullptr;
            };
            it->value->swallow_timer = Core::Timer::create_single_shot(AK::Duration::from_milliseconds(30'000), [view_id] {
                auto it = watches().find(view_id);
                if (it == watches().end() || !it->value->swallowing)
                    return;
                it->value->swallowing = false;
                if (auto view = WebView::ViewImplementation::find_view_by_id(view_id); view.has_value())
                    view->on_received_js_console_result = nullptr;
            });
            it->value->swallow_timer->start();
        });
        state.evaluation_timer->start();
        view.js_console_input(code);
        return;
    }

    if (op.starts_with_bytes("debugger_"sv) || op == "set_breakpoint"sv || op == "remove_breakpoint"sv || op == "resume"sv || op == "scope"sv) {
        handle_debugger_request(view, view_id, request_id, op, request);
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
