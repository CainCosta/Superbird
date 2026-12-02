/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Superbird::Ai {

// What an AI reads of a tab's console and network, kept from the first time it asks for them. Pure data, so the rules
// (the caps, which values are hidden) are tested on their own.

// Cuts text to at most `limit` bytes, on a UTF-8 boundary, saying how much was left out.
std::string cap_text(std::string text, size_t limit);

struct ConsoleEntry {
    // "log", "info", "warn", "error", "debug", "trace" or "exception".
    std::string level;
    std::string text;
    // Where it came from, such as "app.js:12", when the page said.
    std::string source;
    int64_t time_ms { 0 };
};

// The latest messages of one tab's console, up to a number of them.
class ConsoleLog {
public:
    static constexpr size_t CAPACITY = 500;
    static constexpr size_t MAX_ENTRY_BYTES = 4096;

    void add(ConsoleEntry);
    void clear() { m_entries.clear(); m_dropped = 0; }
    size_t size() const { return m_entries.size(); }
    // The messages as lines, oldest first: all of them, or only warnings, errors and exceptions.
    std::string format(bool errors_only) const;

private:
    std::deque<ConsoleEntry> m_entries;
    size_t m_dropped { 0 };
};

using Headers = std::vector<std::pair<std::string, std::string>>;

// Whether a header holds a secret (Authorization, Cookie, Set-Cookie, Proxy-Authorization and the like), whose value
// an AI never reads.
bool is_secret_header(std::string_view name);

struct NetworkEntry {
    uint64_t id { 0 };
    std::string method;
    std::string url;
    // What asked for it ("fetch", "xmlhttprequest", "script", "img", "navigation"...), when the page said.
    std::string initiator;
    std::optional<uint32_t> status;
    std::string content_type;
    Headers request_headers;
    Headers response_headers;
    std::string request_body;
    std::string response_body;
    bool response_body_cut { false };
    std::optional<uint64_t> size;
    std::optional<double> duration_ms;
    std::string failure;
    bool finished { false };
    int64_t started_ms { 0 };
};

// The latest requests of one tab, up to a number of them, with the start of their text bodies.
class NetworkLog {
public:
    static constexpr size_t CAPACITY = 500;
    static constexpr size_t MAX_BODY_BYTES = 16 * 1024;

    NetworkEntry& start(uint64_t id, std::string method, std::string url, std::string initiator, Headers request_headers, std::string_view request_body, int64_t now_ms);
    void response(uint64_t id, uint32_t status, Headers headers);
    void body(uint64_t id, std::string_view chunk);
    void finish(uint64_t id, std::optional<uint64_t> size, std::optional<double> duration_ms, std::string failure);
    void clear() { m_entries.clear(); m_dropped = 0; }
    size_t size() const { return m_entries.size(); }
    NetworkEntry const* find(uint64_t id) const;

    // The requests whose address holds `filter` (all for an empty one), oldest first: method, status, type, size,
    // timing, failure, and with `include_bodies`, their headers (secrets hidden) and the start of text bodies.
    std::string format(std::string_view filter, bool include_bodies) const;

private:
    NetworkEntry* find_mutable(uint64_t id);
    std::deque<NetworkEntry> m_entries;
    size_t m_dropped { 0 };
};

// A body with the values of secret-looking JSON members and form fields ("password", "token", "session", "otp"...)
// replaced by [hidden].
std::string redact_secret_values(std::string_view body);

// Whether a body of this content type is text an AI can read (text/*, JSON, JavaScript, XML, form data).
bool is_text_content_type(std::string_view content_type);

struct CookieFacts {
    std::string name;
    std::string value;
    std::string domain;
    std::string path;
    bool http_only { false };
    bool secure { false };
    std::string same_site;
    // Nothing for a cookie that lasts the session.
    std::optional<int64_t> expires_seconds;
};

// The cookies as lines. The value of an HttpOnly cookie is never shown: the page's own script cannot read it either.
std::string format_cookies(std::vector<CookieFacts> const&);

}
