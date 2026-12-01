/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace Superbird::Ai {

Json Json::boolean(bool value)
{
    Json json;
    json.m_kind = Kind::Boolean;
    json.m_boolean = value;
    return json;
}

Json Json::integer(int64_t value)
{
    Json json;
    json.m_kind = Kind::Integer;
    json.m_integer = value;
    return json;
}

Json Json::number(double value)
{
    Json json;
    json.m_kind = Kind::Number;
    json.m_number = value;
    return json;
}

Json Json::string(std::string value)
{
    Json json;
    json.m_kind = Kind::String;
    json.m_string = std::move(value);
    return json;
}

Json Json::array(std::vector<Json> items)
{
    Json json;
    json.m_kind = Kind::Array;
    json.m_items = std::move(items);
    return json;
}

Json Json::object(std::vector<Member> members)
{
    Json json;
    json.m_kind = Kind::Object;
    json.m_members = std::move(members);
    return json;
}

Json const* Json::find(std::string_view key) const
{
    if (m_kind != Kind::Object)
        return nullptr;
    for (auto const& [name, value] : m_members) {
        if (name == key)
            return &value;
    }
    return nullptr;
}

std::optional<std::string> Json::string_at(std::string_view key) const
{
    auto const* value = find(key);
    if (!value || !value->is_string())
        return std::nullopt;
    return value->m_string;
}

std::optional<int64_t> Json::integer_at(std::string_view key) const
{
    auto const* value = find(key);
    if (!value || !value->is_number())
        return std::nullopt;
    return value->as_integer();
}

std::optional<double> Json::number_at(std::string_view key) const
{
    auto const* value = find(key);
    if (!value || !value->is_number())
        return std::nullopt;
    return value->as_number();
}

std::optional<bool> Json::boolean_at(std::string_view key) const
{
    auto const* value = find(key);
    if (!value || !value->is_boolean())
        return std::nullopt;
    return value->m_boolean;
}

Json& Json::set(std::string key, Json value)
{
    for (auto& member : m_members) {
        if (member.first == key) {
            member.second = std::move(value);
            return *this;
        }
    }
    m_members.emplace_back(std::move(key), std::move(value));
    return *this;
}

void Json::append(Json value)
{
    m_items.push_back(std::move(value));
}

static void append_string(std::string& out, std::string_view text)
{
    out += '"';
    for (unsigned char byte : text) {
        switch (byte) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (byte < 0x20) {
                char escaped[8];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", byte);
                out += escaped;
            } else {
                out += static_cast<char>(byte);
            }
        }
    }
    out += '"';
}

static void serialize_into(std::string& out, Json const& json)
{
    switch (json.kind()) {
    case Json::Kind::Null:
        out += "null";
        return;
    case Json::Kind::Boolean:
        out += json.as_boolean() ? "true" : "false";
        return;
    case Json::Kind::Integer:
        out += std::to_string(json.as_integer());
        return;
    case Json::Kind::Number: {
        auto number = json.as_number();
        if (!std::isfinite(number)) {
            out += "null";
            return;
        }
        char buffer[40];
        std::snprintf(buffer, sizeof(buffer), "%.17g", number);
        out += buffer;
        return;
    }
    case Json::Kind::String:
        append_string(out, json.as_string());
        return;
    case Json::Kind::Array: {
        out += '[';
        bool first = true;
        for (auto const& item : json.items()) {
            if (!first)
                out += ',';
            first = false;
            serialize_into(out, item);
        }
        out += ']';
        return;
    }
    case Json::Kind::Object: {
        out += '{';
        bool first = true;
        for (auto const& [key, value] : json.members()) {
            if (!first)
                out += ',';
            first = false;
            append_string(out, key);
            out += ':';
            serialize_into(out, value);
        }
        out += '}';
        return;
    }
    }
}

std::string Json::serialize() const
{
    std::string out;
    serialize_into(out, *this);
    return out;
}

namespace {

class Parser {
public:
    explicit Parser(std::string_view text)
        : m_text(text)
    {
    }

    std::optional<Json> parse_document()
    {
        auto value = parse_value(0);
        if (!value)
            return std::nullopt;
        skip_whitespace();
        if (m_position != m_text.size())
            return std::nullopt;
        return value;
    }

private:
    // A message nested deeper than this is refused, so a hostile one cannot exhaust the stack.
    static constexpr int MAXIMUM_DEPTH = 64;

    void skip_whitespace()
    {
        while (m_position < m_text.size()) {
            char c = m_text[m_position];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
                break;
            ++m_position;
        }
    }

    bool consume(std::string_view literal)
    {
        if (m_text.substr(m_position, literal.size()) != literal)
            return false;
        m_position += literal.size();
        return true;
    }

    std::optional<Json> parse_value(int depth)
    {
        if (depth > MAXIMUM_DEPTH)
            return std::nullopt;
        skip_whitespace();
        if (m_position >= m_text.size())
            return std::nullopt;
        char c = m_text[m_position];
        if (c == '{')
            return parse_object(depth);
        if (c == '[')
            return parse_array(depth);
        if (c == '"') {
            auto text = parse_string();
            if (!text)
                return std::nullopt;
            return Json::string(std::move(*text));
        }
        if (consume("true"))
            return Json::boolean(true);
        if (consume("false"))
            return Json::boolean(false);
        if (consume("null"))
            return Json::null();
        return parse_number();
    }

    std::optional<Json> parse_number()
    {
        auto start = m_position;
        bool is_integer = true;
        if (m_position < m_text.size() && m_text[m_position] == '-')
            ++m_position;
        auto digits_start = m_position;
        while (m_position < m_text.size() && m_text[m_position] >= '0' && m_text[m_position] <= '9')
            ++m_position;
        if (m_position == digits_start)
            return std::nullopt;
        if (m_position < m_text.size() && m_text[m_position] == '.') {
            is_integer = false;
            ++m_position;
            auto fraction_start = m_position;
            while (m_position < m_text.size() && m_text[m_position] >= '0' && m_text[m_position] <= '9')
                ++m_position;
            if (m_position == fraction_start)
                return std::nullopt;
        }
        if (m_position < m_text.size() && (m_text[m_position] == 'e' || m_text[m_position] == 'E')) {
            is_integer = false;
            ++m_position;
            if (m_position < m_text.size() && (m_text[m_position] == '+' || m_text[m_position] == '-'))
                ++m_position;
            auto exponent_start = m_position;
            while (m_position < m_text.size() && m_text[m_position] >= '0' && m_text[m_position] <= '9')
                ++m_position;
            if (m_position == exponent_start)
                return std::nullopt;
        }
        std::string token(m_text.substr(start, m_position - start));
        if (is_integer && token.size() <= 18)
            return Json::integer(std::strtoll(token.c_str(), nullptr, 10));
        return Json::number(std::strtod(token.c_str(), nullptr));
    }

    static void append_utf8(std::string& out, uint32_t code_point)
    {
        if (code_point < 0x80) {
            out += static_cast<char>(code_point);
        } else if (code_point < 0x800) {
            out += static_cast<char>(0xC0 | (code_point >> 6));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        } else if (code_point < 0x10000) {
            out += static_cast<char>(0xE0 | (code_point >> 12));
            out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (code_point >> 18));
            out += static_cast<char>(0x80 | ((code_point >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((code_point >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (code_point & 0x3F));
        }
    }

    std::optional<uint32_t> parse_hex4()
    {
        if (m_position + 4 > m_text.size())
            return std::nullopt;
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_text[m_position++];
            value <<= 4;
            if (c >= '0' && c <= '9')
                value |= c - '0';
            else if (c >= 'a' && c <= 'f')
                value |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                value |= c - 'A' + 10;
            else
                return std::nullopt;
        }
        return value;
    }

    std::optional<std::string> parse_string()
    {
        ++m_position; // The opening quote.
        std::string out;
        while (m_position < m_text.size()) {
            unsigned char c = m_text[m_position++];
            if (c == '"')
                return out;
            if (c < 0x20)
                return std::nullopt;
            if (c != '\\') {
                out += static_cast<char>(c);
                continue;
            }
            if (m_position >= m_text.size())
                return std::nullopt;
            char escape = m_text[m_position++];
            switch (escape) {
            case '"':
            case '\\':
            case '/':
                out += escape;
                break;
            case 'b':
                out += '\b';
                break;
            case 'f':
                out += '\f';
                break;
            case 'n':
                out += '\n';
                break;
            case 'r':
                out += '\r';
                break;
            case 't':
                out += '\t';
                break;
            case 'u': {
                auto code_point = parse_hex4();
                if (!code_point)
                    return std::nullopt;
                if (*code_point >= 0xD800 && *code_point <= 0xDBFF) {
                    if (!consume("\\u"))
                        return std::nullopt;
                    auto low = parse_hex4();
                    if (!low || *low < 0xDC00 || *low > 0xDFFF)
                        return std::nullopt;
                    code_point = 0x10000 + ((*code_point - 0xD800) << 10) + (*low - 0xDC00);
                } else if (*code_point >= 0xDC00 && *code_point <= 0xDFFF) {
                    return std::nullopt;
                }
                append_utf8(out, *code_point);
                break;
            }
            default:
                return std::nullopt;
            }
        }
        return std::nullopt;
    }

    std::optional<Json> parse_array(int depth)
    {
        ++m_position;
        auto array = Json::array();
        skip_whitespace();
        if (consume("]"))
            return array;
        while (true) {
            auto item = parse_value(depth + 1);
            if (!item)
                return std::nullopt;
            array.append(std::move(*item));
            skip_whitespace();
            if (consume(","))
                continue;
            if (consume("]"))
                return array;
            return std::nullopt;
        }
    }

    std::optional<Json> parse_object(int depth)
    {
        ++m_position;
        auto object = Json::object();
        skip_whitespace();
        if (consume("}"))
            return object;
        while (true) {
            skip_whitespace();
            if (m_position >= m_text.size() || m_text[m_position] != '"')
                return std::nullopt;
            auto key = parse_string();
            if (!key)
                return std::nullopt;
            skip_whitespace();
            if (!consume(":"))
                return std::nullopt;
            auto value = parse_value(depth + 1);
            if (!value)
                return std::nullopt;
            object.set(std::move(*key), std::move(*value));
            skip_whitespace();
            if (consume(","))
                continue;
            if (consume("}"))
                return object;
            return std::nullopt;
        }
    }

    std::string_view m_text;
    size_t m_position { 0 };
};

}

std::optional<Json> Json::parse(std::string_view text)
{
    return Parser(text).parse_document();
}

static Json jsonrpc_message()
{
    return Json::object({ { "jsonrpc", Json::string("2.0") } });
}

Json jsonrpc_request(Json id, std::string method, Json params)
{
    auto message = jsonrpc_message();
    message.set("id", std::move(id));
    message.set("method", Json::string(std::move(method)));
    message.set("params", std::move(params));
    return message;
}

Json jsonrpc_notification(std::string method, Json params)
{
    auto message = jsonrpc_message();
    message.set("method", Json::string(std::move(method)));
    message.set("params", std::move(params));
    return message;
}

Json jsonrpc_result(Json id, Json result)
{
    auto message = jsonrpc_message();
    message.set("id", std::move(id));
    message.set("result", std::move(result));
    return message;
}

Json jsonrpc_error(Json id, int64_t code, std::string text)
{
    auto message = jsonrpc_message();
    message.set("id", std::move(id));
    message.set("error", Json::object({ { "code", Json::integer(code) }, { "message", Json::string(std::move(text)) } }));
    return message;
}

}
