/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/DevLog.h>

#include <algorithm>
#include <cstdio>

namespace Superbird::Ai {

static std::string lowercase(std::string_view text)
{
    std::string result(text);
    for (auto& c : result) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return result;
}

std::string cap_text(std::string text, size_t limit)
{
    if (text.size() <= limit)
        return text;
    auto end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80)
        --end;
    auto left_out = text.size() - end;
    text.resize(end);
    return text + "… [" + std::to_string(left_out) + " more bytes]";
}

void ConsoleLog::add(ConsoleEntry entry)
{
    entry.text = cap_text(std::move(entry.text), MAX_ENTRY_BYTES);
    m_entries.push_back(std::move(entry));
    while (m_entries.size() > CAPACITY) {
        m_entries.pop_front();
        ++m_dropped;
    }
}

std::string ConsoleLog::format(bool errors_only) const
{
    std::string text;
    if (m_dropped > 0)
        text += "(" + std::to_string(m_dropped) + " older messages were dropped)\n";
    size_t shown = 0;
    for (auto const& entry : m_entries) {
        if (errors_only && entry.level != "error" && entry.level != "warn" && entry.level != "exception")
            continue;
        text += "[" + entry.level + "] " + entry.text;
        if (!entry.source.empty())
            text += "  (" + entry.source + ")";
        text += "\n";
        ++shown;
    }
    if (shown == 0)
        text += errors_only ? "No warnings or errors since Superbird started listening to this tab.\n" : "No console messages since Superbird started listening to this tab.\n";
    return text;
}

bool is_secret_header(std::string_view name)
{
    auto lower = lowercase(name);
    return lower == "authorization" || lower == "proxy-authorization" || lower == "cookie" || lower == "set-cookie"
        || lower == "x-csrf-token" || lower == "x-xsrf-token" || lower == "x-api-key" || lower == "x-auth-token"
        || lower.find("token") != std::string::npos || lower.find("secret") != std::string::npos
        || lower.find("api-key") != std::string::npos || lower.find("apikey") != std::string::npos;
}

static bool is_secret_key(std::string_view key)
{
    auto lower = lowercase(key);
    for (std::string_view word : { "password", "passwd", "pass", "pwd", "token", "secret", "otp", "session", "auth", "credential", "apikey", "api_key", "csrf", "xsrf", "jwt", "pin", "cvv", "card" }) {
        if (lower.find(word) != std::string::npos)
            return true;
    }
    return lower == "code" || lower == "key";
}

std::string redact_secret_values(std::string_view body)
{
    std::string out;
    size_t at = 0;
    while (at < body.size()) {
        // A JSON member: "key" : value
        if (body[at] == '"') {
            // NB: A quote with a backslash before it is part of the string.
            auto key_end = at + 1;
            while (key_end < body.size() && body[key_end] != '"')
                key_end += body[key_end] == '\\' ? 2 : 1;
            if (key_end >= body.size()) {
                out += body.substr(at);
                break;
            }
            auto key = body.substr(at + 1, key_end - at - 1);
            out += body.substr(at, key_end - at + 1);
            at = key_end + 1;
            auto colon = at;
            while (colon < body.size() && (body[colon] == ' ' || body[colon] == '\t' || body[colon] == '\n' || body[colon] == '\r'))
                ++colon;
            if (colon < body.size() && body[colon] == ':' && is_secret_key(key)) {
                out += body.substr(at, colon - at + 1);
                auto value = colon + 1;
                while (value < body.size() && (body[value] == ' ' || body[value] == '\t' || body[value] == '\n' || body[value] == '\r'))
                    ++value;
                auto value_end = value;
                if (value < body.size() && body[value] == '"') {
                    value_end = value + 1;
                    while (value_end < body.size() && body[value_end] != '"')
                        value_end += body[value_end] == '\\' ? 2 : 1;
                    value_end = std::min(value_end + 1, body.size());
                } else {
                    while (value_end < body.size() && body[value_end] != ',' && body[value_end] != '}' && body[value_end] != ']' && body[value_end] != '\n')
                        ++value_end;
                }
                out += "\"[hidden]\"";
                at = value_end;
            }
            continue;
        }
        // A form field: key=value&
        if (body[at] == '=' ) {
            auto key_start = out.find_last_of("&?;\n ");
            auto key = key_start == std::string::npos ? std::string_view(out) : std::string_view(out).substr(key_start + 1);
            out += '=';
            ++at;
            if (!key.empty() && key.find('"') == std::string_view::npos && is_secret_key(key)) {
                auto value_end = body.find_first_of("&;\n ", at);
                out += "[hidden]";
                at = value_end == std::string_view::npos ? body.size() : value_end;
            }
            continue;
        }
        out += body[at++];
    }
    return out;
}

bool is_text_content_type(std::string_view content_type)
{
    auto type = lowercase(content_type.substr(0, content_type.find(';')));
    while (!type.empty() && type.back() == ' ')
        type.pop_back();
    return type.starts_with("text/") || type.ends_with("+json") || type.ends_with("+xml") || type == "application/json"
        || type == "application/javascript" || type == "application/ecmascript" || type == "application/xml"
        || type == "application/x-www-form-urlencoded" || type == "application/graphql";
}

NetworkEntry* NetworkLog::find_mutable(uint64_t id)
{
    for (auto it = m_entries.rbegin(); it != m_entries.rend(); ++it) {
        if (it->id == id)
            return &*it;
    }
    return nullptr;
}

NetworkEntry const* NetworkLog::find(uint64_t id) const
{
    return const_cast<NetworkLog*>(this)->find_mutable(id);
}

static std::string header_value(Headers const& headers, std::string_view name)
{
    for (auto const& [key, value] : headers) {
        if (lowercase(key) == name)
            return value;
    }
    return {};
}

NetworkEntry& NetworkLog::start(uint64_t id, std::string method, std::string url, std::string initiator, Headers request_headers, std::string_view request_body, int64_t now_ms)
{
    NetworkEntry entry;
    entry.id = id;
    entry.method = std::move(method);
    entry.url = std::move(url);
    entry.initiator = std::move(initiator);
    // NB: A request's body is never kept: it is where a sign-in form puts the password.
    (void)request_body;
    entry.request_headers = std::move(request_headers);
    entry.started_ms = now_ms;
    m_entries.push_back(std::move(entry));
    while (m_entries.size() > CAPACITY) {
        m_entries.pop_front();
        ++m_dropped;
    }
    return m_entries.back();
}

void NetworkLog::response(uint64_t id, uint32_t status, Headers headers)
{
    auto* entry = find_mutable(id);
    if (!entry)
        return;
    entry->status = status;
    entry->content_type = header_value(headers, "content-type");
    entry->response_headers = std::move(headers);
}

void NetworkLog::body(uint64_t id, std::string_view chunk)
{
    auto* entry = find_mutable(id);
    if (!entry || entry->response_body_cut || !is_text_content_type(entry->content_type))
        return;
    auto room = MAX_BODY_BYTES - std::min(MAX_BODY_BYTES, entry->response_body.size());
    if (chunk.size() > room) {
        entry->response_body += chunk.substr(0, room);
        entry->response_body = cap_text(std::move(entry->response_body), MAX_BODY_BYTES);
        entry->response_body_cut = true;
        return;
    }
    entry->response_body += chunk;
}

void NetworkLog::finish(uint64_t id, std::optional<uint64_t> size, std::optional<double> duration_ms, std::string failure)
{
    auto* entry = find_mutable(id);
    if (!entry)
        return;
    entry->finished = true;
    entry->size = size;
    entry->duration_ms = duration_ms;
    entry->failure = std::move(failure);
}

static std::string format_headers(Headers const& headers)
{
    std::string text;
    for (auto const& [name, value] : headers)
        text += "    " + name + ": " + (is_secret_header(name) ? std::string("[hidden]") : cap_text(value, 512)) + "\n";
    return text;
}

std::string NetworkLog::format(std::string_view filter, bool include_bodies) const
{
    std::string text;
    if (m_dropped > 0)
        text += "(" + std::to_string(m_dropped) + " older requests were dropped)\n";
    auto wanted = lowercase(filter);
    size_t shown = 0;
    for (auto const& entry : m_entries) {
        if (!wanted.empty() && lowercase(entry.url).find(wanted) == std::string::npos)
            continue;
        ++shown;
        // NB: An address can carry a secret too (?access_token=, ?code=).
        text += "#" + std::to_string(entry.id) + " " + entry.method + " " + cap_text(redact_secret_values(entry.url), 2048);
        text += " | " + (entry.status ? std::to_string(*entry.status) : std::string(entry.finished ? "no response" : "pending"));
        if (!entry.initiator.empty())
            text += " | " + entry.initiator;
        if (!entry.content_type.empty())
            text += " | " + entry.content_type;
        if (entry.size)
            text += " | " + std::to_string(*entry.size) + " bytes";
        if (entry.duration_ms) {
            char buffer[32];
            std::snprintf(buffer, sizeof(buffer), "%.0f ms", *entry.duration_ms);
            text += " | " + std::string(buffer);
        }
        if (!entry.failure.empty())
            text += " | failed: " + entry.failure;
        text += "\n";
        if (!include_bodies)
            continue;
        if (!entry.request_headers.empty())
            text += "  request headers:\n" + format_headers(entry.request_headers);
        if (!entry.request_headers.empty() || entry.method != "GET")
            text += "  request body: never shown\n";
        if (!entry.response_headers.empty())
            text += "  response headers:\n" + format_headers(entry.response_headers);
        if (!entry.response_body.empty())
            text += "  response body (secrets hidden):\n    " + redact_secret_values(entry.response_body) + "\n";
    }
    if (shown == 0)
        text += wanted.empty() ? "No requests since Superbird started listening to this tab. Reload it to see its loads.\n" : "No requests match.\n";
    return text;
}

std::string format_cookies(std::vector<CookieFacts> const& cookies)
{
    if (cookies.empty())
        return "No cookies for this address.";
    std::string text;
    for (auto const& cookie : cookies) {
        text += cookie.name + " = " + (cookie.http_only ? std::string("[HttpOnly, hidden]") : cap_text(cookie.value, 1024));
        text += " | domain " + cookie.domain + " | path " + cookie.path;
        if (cookie.secure)
            text += " | Secure";
        if (cookie.http_only)
            text += " | HttpOnly";
        if (!cookie.same_site.empty())
            text += " | SameSite=" + cookie.same_site;
        text += cookie.expires_seconds ? " | expires " + std::to_string(*cookie.expires_seconds) : std::string(" | session");
        text += "\n";
    }
    return text;
}

}
