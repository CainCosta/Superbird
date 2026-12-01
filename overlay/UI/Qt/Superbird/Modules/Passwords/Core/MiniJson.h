/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

// A small Qt-free JSON reader for the password providers' server and CLI answers.
namespace Superbird::Passwords::MiniJson {

inline bool equals_ignoring_ascii_case(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

struct Value {
    using Object = std::map<std::string, Value, std::less<>>;
    using Array = std::vector<Value>;
    std::variant<std::nullptr_t, bool, double, std::string, Array, Object> value { nullptr };

    bool is_object() const { return std::holds_alternative<Object>(value); }
    bool is_array() const { return std::holds_alternative<Array>(value); }
    bool is_string() const { return std::holds_alternative<std::string>(value); }
    bool is_null() const { return std::holds_alternative<std::nullptr_t>(value); }

    Object const* as_object() const { return std::get_if<Object>(&value); }
    Object* as_object() { return std::get_if<Object>(&value); }
    Array const* as_array() const { return std::get_if<Array>(&value); }
    std::string const* as_string() const { return std::get_if<std::string>(&value); }
    bool as_bool(bool fallback = false) const
    {
        if (auto const* b = std::get_if<bool>(&value))
            return *b;
        return fallback;
    }

    // The member with exactly this key.
    Value const* get(std::string_view key) const
    {
        auto const* object = as_object();
        if (!object)
            return nullptr;
        auto it = object->find(key);
        return it == object->end() ? nullptr : &it->second;
    }

    std::string get_string(std::string_view key) const { return string_of(get(key)); }

    // The member with this key, else the first one whose key differs only in ASCII case (servers vary the casing,
    // `kdf` vs `Kdf`, `id` vs `Id`).
    Value const* get_ci(std::string_view key) const
    {
        if (auto const* exact = get(key))
            return exact;
        if (auto const* object = as_object()) {
            for (auto const& [k, v] : *object) {
                if (equals_ignoring_ascii_case(k, key))
                    return &v;
            }
        }
        return nullptr;
    }

    std::string get_string_ci(std::string_view key) const { return string_of(get_ci(key)); }

    // A number, or a string that holds only a decimal integer.
    std::optional<int64_t> get_int_ci(std::string_view key) const
    {
        auto const* node = get_ci(key);
        if (!node)
            return std::nullopt;
        if (auto const* d = std::get_if<double>(&node->value))
            return static_cast<int64_t>(*d);
        if (auto const* s = node->as_string(); s && !s->empty()) {
            char* end_ptr = nullptr;
            long long parsed = std::strtoll(s->c_str(), &end_ptr, 10);
            if (end_ptr == s->c_str() + s->size())
                return static_cast<int64_t>(parsed);
        }
        return std::nullopt;
    }

    bool get_bool_ci(std::string_view key, bool fallback = false) const
    {
        auto const* node = get_ci(key);
        return node ? node->as_bool(fallback) : fallback;
    }

private:
    static std::string string_of(Value const* node)
    {
        if (!node || !node->is_string())
            return {};
        return *node->as_string();
    }
};

// Strict RFC 8259 syntax, whole input. Of duplicate keys the first wins.
class Parser {
public:
    static std::optional<Value> parse(std::string_view input) { return Parser(input).parse_document(); }

private:
    explicit Parser(std::string_view input)
        : m_input(input)
    {
    }

    std::optional<Value> parse_document()
    {
        skip_ws();
        auto node = parse_value();
        if (!node)
            return std::nullopt;
        skip_ws();
        if (m_pos != m_input.size())
            return std::nullopt;
        return node;
    }

    bool at_digit() const { return m_pos < m_input.size() && std::isdigit(static_cast<unsigned char>(m_input[m_pos])); }

    void skip_ws()
    {
        while (m_pos < m_input.size() && std::isspace(static_cast<unsigned char>(m_input[m_pos])))
            ++m_pos;
    }

    void skip_digits()
    {
        while (at_digit())
            ++m_pos;
    }

    bool consume(char expected)
    {
        if (m_pos < m_input.size() && m_input[m_pos] == expected) {
            ++m_pos;
            return true;
        }
        return false;
    }

    bool consume_word(std::string_view word)
    {
        if (m_input.substr(m_pos, word.size()) != word)
            return false;
        m_pos += word.size();
        return true;
    }

    std::optional<Value> parse_value()
    {
        skip_ws();
        if (m_pos >= m_input.size())
            return std::nullopt;
        char c = m_input[m_pos];
        if (c == '{')
            return parse_object();
        if (c == '[')
            return parse_array();
        if (c == '"') {
            auto s = parse_string();
            if (!s)
                return std::nullopt;
            return Value { std::move(*s) };
        }
        if (c == 't' && consume_word("true"))
            return Value { true };
        if (c == 'f' && consume_word("false"))
            return Value { false };
        if (c == 'n' && consume_word("null"))
            return Value { nullptr };
        if (c == '-' || (c >= '0' && c <= '9'))
            return parse_number();
        return std::nullopt;
    }

    std::optional<Value> parse_object()
    {
        if (!consume('{'))
            return std::nullopt;
        Value::Object object;
        skip_ws();
        if (consume('}'))
            return Value { std::move(object) };
        while (true) {
            skip_ws();
            auto key = parse_string();
            if (!key)
                return std::nullopt;
            skip_ws();
            if (!consume(':'))
                return std::nullopt;
            auto value = parse_value();
            if (!value)
                return std::nullopt;
            object.emplace(std::move(*key), std::move(*value));
            skip_ws();
            if (consume('}'))
                return Value { std::move(object) };
            if (!consume(','))
                return std::nullopt;
        }
    }

    std::optional<Value> parse_array()
    {
        if (!consume('['))
            return std::nullopt;
        Value::Array array;
        skip_ws();
        if (consume(']'))
            return Value { std::move(array) };
        while (true) {
            auto value = parse_value();
            if (!value)
                return std::nullopt;
            array.push_back(std::move(*value));
            skip_ws();
            if (consume(']'))
                return Value { std::move(array) };
            if (!consume(','))
                return std::nullopt;
        }
    }

    static void append_utf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7F) {
            out.push_back(static_cast<char>(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(static_cast<char>(0xC0 | ((cp >> 6) & 0x1F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(static_cast<char>(0xE0 | ((cp >> 12) & 0x0F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | ((cp >> 18) & 0x07)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }

    std::optional<uint32_t> parse_hex4()
    {
        if (m_pos + 4 > m_input.size())
            return std::nullopt;
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_input[m_pos++];
            v <<= 4;
            if (c >= '0' && c <= '9')
                v |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                v |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                v |= static_cast<uint32_t>(c - 'A' + 10);
            else
                return std::nullopt;
        }
        return v;
    }

    // Appends the code point of a `\u` escape (and the low half of a surrogate pair that follows it).
    bool parse_unicode_escape(std::string& out)
    {
        auto cp = parse_hex4();
        if (!cp)
            return false;
        bool high_surrogate = *cp >= 0xD800 && *cp <= 0xDBFF;
        if (high_surrogate && m_input.substr(m_pos, 2) == "\\u") {
            m_pos += 2;
            auto low = parse_hex4();
            if (!low || *low < 0xDC00 || *low > 0xDFFF)
                return false;
            append_utf8(out, 0x10000 + (((*cp - 0xD800) << 10) | (*low - 0xDC00)));
            return true;
        }
        append_utf8(out, *cp);
        return true;
    }

    std::optional<std::string> parse_string()
    {
        if (!consume('"'))
            return std::nullopt;
        std::string out;
        while (m_pos < m_input.size()) {
            char c = m_input[m_pos++];
            if (c == '"')
                return out;
            if (c != '\\') {
                out.push_back(c);
                continue;
            }
            if (m_pos >= m_input.size())
                return std::nullopt;
            char escape = m_input[m_pos++];
            switch (escape) {
            case '"':
            case '\\':
            case '/':
                out.push_back(escape);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u':
                if (!parse_unicode_escape(out))
                    return std::nullopt;
                break;
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Value> parse_number()
    {
        size_t start = m_pos;
        consume('-');
        if (!at_digit())
            return std::nullopt;
        skip_digits();
        if (consume('.'))
            skip_digits();
        if (consume('e') || consume('E')) {
            if (!consume('+'))
                consume('-');
            skip_digits();
        }
        std::string number(m_input.substr(start, m_pos - start));
        char* end_ptr = nullptr;
        double value = std::strtod(number.c_str(), &end_ptr);
        if (end_ptr != number.c_str() + number.size())
            return std::nullopt;
        return Value { value };
    }

    std::string_view m_input;
    size_t m_pos { 0 };
};

}
