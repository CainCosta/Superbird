/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Superbird::Ai {

// A JSON value for the AI connection's messages. It keeps the library-free shape the other Superbird cores have, so the
// protocol and the safety rules can be tested without the browser's libraries.
class Json {
public:
    enum class Kind : uint8_t {
        Null,
        Boolean,
        Integer,
        Number,
        String,
        Array,
        Object,
    };
    using Member = std::pair<std::string, Json>;

    Json() = default;
    static Json null() { return {}; }
    static Json boolean(bool);
    static Json integer(int64_t);
    static Json number(double);
    static Json string(std::string);
    static Json array(std::vector<Json> = {});
    static Json object(std::vector<Member> = {});

    Kind kind() const { return m_kind; }
    bool is_null() const { return m_kind == Kind::Null; }
    bool is_string() const { return m_kind == Kind::String; }
    bool is_object() const { return m_kind == Kind::Object; }
    bool is_array() const { return m_kind == Kind::Array; }
    bool is_boolean() const { return m_kind == Kind::Boolean; }
    bool is_integer() const { return m_kind == Kind::Integer; }
    bool is_number() const { return m_kind == Kind::Integer || m_kind == Kind::Number; }

    bool as_boolean() const { return m_boolean; }
    int64_t as_integer() const { return m_kind == Kind::Number ? static_cast<int64_t>(m_number) : m_integer; }
    double as_number() const { return m_kind == Kind::Integer ? static_cast<double>(m_integer) : m_number; }
    std::string const& as_string() const { return m_string; }
    std::vector<Json> const& items() const { return m_items; }
    std::vector<Member> const& members() const { return m_members; }

    // The member of an object, or nothing.
    Json const* find(std::string_view key) const;
    // Typed reads of an object's member: nothing when the member is missing or another type.
    std::optional<std::string> string_at(std::string_view key) const;
    std::optional<int64_t> integer_at(std::string_view key) const;
    std::optional<double> number_at(std::string_view key) const;
    std::optional<bool> boolean_at(std::string_view key) const;

    Json& set(std::string key, Json value);
    void append(Json value);

    std::string serialize() const;
    // Nothing when the text is not exactly one JSON value.
    static std::optional<Json> parse(std::string_view);

private:
    Kind m_kind { Kind::Null };
    bool m_boolean { false };
    int64_t m_integer { 0 };
    double m_number { 0 };
    std::string m_string;
    std::vector<Json> m_items;
    std::vector<Member> m_members;
};

// JSON-RPC 2.0 messages, as both the MCP connection and the agent pane speak it.
Json jsonrpc_request(Json id, std::string method, Json params);
Json jsonrpc_notification(std::string method, Json params);
Json jsonrpc_result(Json id, Json result);
Json jsonrpc_error(Json id, int64_t code, std::string message);

}
