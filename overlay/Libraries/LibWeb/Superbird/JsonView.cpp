/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Superbird/JsonView.h>

#include <cstdint>
#include <vector>

namespace Superbird::JsonView {

namespace {

// Deeper documents fall back to the raw text, so a hostile file can't exhaust the stack.
constexpr int max_depth = 256;

void append_escaped(std::string& out, std::string_view text)
{
    for (char c : text) {
        switch (c) {
        case '&':
            out += "&amp;";
            break;
        case '<':
            out += "&lt;";
            break;
        case '>':
            out += "&gt;";
            break;
        case '"':
            out += "&quot;";
            break;
        default:
            out += c;
        }
    }
}

void append_utf8(std::string& out, uint32_t code_point)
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

class Renderer {
public:
    Renderer(std::string_view source, Options const& options)
        : m_source(source)
        , m_options(options)
    {
    }

    Failure failure() const { return m_failure; }

    // Two passes: the first learns how many members each object and array has, so the second can write the count
    // into each one's summary as it goes, without editing the output afterwards.
    std::optional<Rendering> run()
    {
        if (!run_pass())
            return {};
        // Without a tree there are no counts to write, so one pass is enough.
        if (!m_options.build_tree)
            return Rendering { {}, std::move(m_pretty) };
        m_position = 0;
        m_tree.clear();
        m_pretty.clear();
        m_have_counts = true;
        m_next_container = 0;
        if (!run_pass())
            return {};
        return Rendering { std::move(m_tree), std::move(m_pretty) };
    }

private:
    bool run_pass()
    {
        skip_whitespace();
        m_tree += "<ul class=\"json-tree\">";
        if (!value({}, 0))
            return false;
        // The budgets are checked before each value, so the last one is checked here.
        if (!m_options.build_tree)
            m_tree.clear();
        if (outgrew_budget())
            return false;
        m_tree += "</ul>";
        skip_whitespace();
        if (m_position != m_source.size())
            return false;
        m_pretty += '\n';
        return true;
    }

    bool outgrew_budget()
    {
        if (m_tree.size() <= m_options.max_tree_size && m_pretty.size() <= m_options.max_pretty_size)
            return false;
        m_failure = Failure::TooLarge;
        return true;
    }

    void skip_whitespace()
    {
        while (m_position < m_source.size()) {
            char c = m_source[m_position];
            if (c != ' ' && c != '\t' && c != '\n' && c != '\r')
                break;
            ++m_position;
        }
    }

    bool consume(char c)
    {
        if (m_position < m_source.size() && m_source[m_position] == c) {
            ++m_position;
            return true;
        }
        return false;
    }

    std::optional<std::string_view> consume_keyword()
    {
        for (std::string_view keyword : { "true", "false", "null" }) {
            if (m_source.substr(m_position, keyword.size()) == keyword) {
                m_position += keyword.size();
                return keyword;
            }
        }
        return {};
    }

    // Parses a string and returns its decoded value. The opening quote has not been consumed yet.
    std::optional<std::string> string()
    {
        if (!consume('"'))
            return {};
        std::string decoded;
        while (m_position < m_source.size()) {
            auto c = static_cast<unsigned char>(m_source[m_position++]);
            if (c == '"')
                return decoded;
            if (c < 0x20)
                return {};
            if (c != '\\') {
                decoded += static_cast<char>(c);
                continue;
            }
            if (m_position >= m_source.size())
                return {};
            char escape = m_source[m_position++];
            switch (escape) {
            case '"':
            case '\\':
            case '/':
                decoded += escape;
                break;
            case 'b':
                decoded += '\b';
                break;
            case 'f':
                decoded += '\f';
                break;
            case 'n':
                decoded += '\n';
                break;
            case 'r':
                decoded += '\r';
                break;
            case 't':
                decoded += '\t';
                break;
            case 'u': {
                auto unit = hex4();
                if (!unit.has_value())
                    return {};
                uint32_t code_point = *unit;
                if (code_point >= 0xD800 && code_point <= 0xDBFF && m_source.substr(m_position, 2) == "\\u") {
                    auto saved = m_position;
                    m_position += 2;
                    auto low = hex4();
                    if (low.has_value() && *low >= 0xDC00 && *low <= 0xDFFF)
                        code_point = 0x10000 + ((code_point - 0xD800) << 10) + (*low - 0xDC00);
                    else
                        m_position = saved;
                }
                // A lone surrogate can't be written as UTF-8; show the replacement character for it.
                if (code_point >= 0xD800 && code_point <= 0xDFFF)
                    code_point = 0xFFFD;
                append_utf8(decoded, code_point);
                break;
            }
            default:
                return {};
            }
        }
        return {};
    }

    std::optional<uint32_t> hex4()
    {
        if (m_position + 4 > m_source.size())
            return {};
        uint32_t value = 0;
        for (int i = 0; i < 4; ++i) {
            char c = m_source[m_position++];
            value <<= 4;
            if (c >= '0' && c <= '9')
                value |= static_cast<uint32_t>(c - '0');
            else if (c >= 'a' && c <= 'f')
                value |= static_cast<uint32_t>(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                value |= static_cast<uint32_t>(c - 'A' + 10);
            else
                return {};
        }
        return value;
    }

    std::optional<std::string_view> number()
    {
        auto start = m_position;
        auto digits = [&] {
            auto before = m_position;
            while (m_position < m_source.size() && m_source[m_position] >= '0' && m_source[m_position] <= '9')
                ++m_position;
            return m_position > before;
        };
        consume('-');
        if (consume('0')) {
        } else if (!digits()) {
            return {};
        }
        if (consume('.') && !digits())
            return {};
        if (m_position < m_source.size() && (m_source[m_position] == 'e' || m_source[m_position] == 'E')) {
            ++m_position;
            if (!consume('+'))
                consume('-');
            if (!digits())
                return {};
        }
        return m_source.substr(start, m_position - start);
    }

    void indent(int depth)
    {
        m_pretty.append(static_cast<size_t>(depth) * 2, ' ');
    }

    void open_item(std::optional<std::string> const& key)
    {
        m_tree += "<li>";
        if (key.has_value()) {
            m_tree += "<span class=\"json-key\">";
            append_escaped(m_tree, *key);
            m_tree += "</span>: ";
        }
    }

    static bool looks_like_url(std::string_view text)
    {
        if (text.find_first_of(" \t\n\r\"<>") != std::string_view::npos)
            return false;
        return text.starts_with("https://") || text.starts_with("http://");
    }

    // Parses one value, writing it to both the tree and the pretty text. The key, if any, is the member name the
    // value belongs to.
    bool value(std::optional<std::string> const& key, int depth)
    {
        if (depth > max_depth) {
            m_failure = Failure::TooDeep;
            return false;
        }
        // Without a tree, its markup is still written as the value is parsed, but only one value's worth is kept.
        if (!m_options.build_tree)
            m_tree.clear();
        if (outgrew_budget())
            return false;
        skip_whitespace();
        if (m_position >= m_source.size())
            return false;
        char c = m_source[m_position];

        if (c == '{' || c == '[')
            return container(key, depth, c == '{');

        open_item(key);
        if (c == '"') {
            auto text = string();
            if (!text.has_value())
                return false;
            m_pretty += '"';
            append_json_string(m_pretty, *text);
            m_pretty += '"';
            if (looks_like_url(*text)) {
                m_tree += "<a class=\"json-string\" href=\"";
                append_escaped(m_tree, *text);
                m_tree += "\" rel=\"noreferrer\">&quot;";
                append_escaped(m_tree, *text);
                m_tree += "&quot;</a>";
            } else {
                m_tree += "<span class=\"json-string\">&quot;";
                append_escaped(m_tree, *text);
                m_tree += "&quot;</span>";
            }
        } else if (auto literal = consume_keyword(); literal.has_value()) {
            m_pretty += *literal;
            m_tree += std::string("<span class=\"json-") + (*literal == "null" ? "null" : "bool") + "\">" + std::string(*literal) + "</span>";
        } else {
            auto text = number();
            if (!text.has_value())
                return false;
            m_pretty += *text;
            m_tree += "<span class=\"json-number\">";
            m_tree += *text;
            m_tree += "</span>";
        }
        m_tree += "</li>";
        return true;
    }

    static void append_json_string(std::string& out, std::string_view text)
    {
        for (char c : text) {
            switch (c) {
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
            case '\b':
                out += "\\b";
                break;
            case '\f':
                out += "\\f";
                break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    static constexpr char hex[] = "0123456789abcdef";
                    out += "\\u00";
                    out += hex[(c >> 4) & 0xF];
                    out += hex[c & 0xF];
                } else {
                    out += c;
                }
            }
        }
    }

    bool container(std::optional<std::string> const& key, int depth, bool is_object)
    {
        ++m_position;
        char open = is_object ? '{' : '[';
        char close = is_object ? '}' : ']';

        m_tree += "<li><details open><summary>";
        if (key.has_value()) {
            m_tree += "<span class=\"json-key\">";
            append_escaped(m_tree, *key);
            m_tree += "</span>: ";
        }
        auto index = m_next_container++;
        if (m_options.build_tree && !m_have_counts)
            m_counts.push_back(0);
        m_tree += "<span class=\"json-brace\">";
        m_tree += open;
        m_tree += "</span><span class=\"json-count\">";
        if (m_options.build_tree && m_have_counts) {
            auto known = m_counts[index];
            m_tree += std::to_string(known) + (is_object ? (known == 1 ? " key" : " keys") : (known == 1 ? " item" : " items"));
        }
        m_tree += "</span></summary><ul>";
        m_pretty += open;

        size_t count = 0;
        skip_whitespace();
        if (!consume(close)) {
            while (true) {
                m_pretty += '\n';
                indent(depth + 1);
                std::optional<std::string> member_key;
                if (is_object) {
                    skip_whitespace();
                    member_key = string();
                    if (!member_key.has_value())
                        return false;
                    skip_whitespace();
                    if (!consume(':'))
                        return false;
                    m_pretty += '"';
                    append_json_string(m_pretty, *member_key);
                    m_pretty += "\": ";
                } else {
                    member_key = std::to_string(count);
                }
                if (!value(member_key, depth + 1))
                    return false;
                ++count;
                skip_whitespace();
                if (consume(',')) {
                    m_pretty += ',';
                    continue;
                }
                if (consume(close))
                    break;
                return false;
            }
            m_pretty += '\n';
            indent(depth);
        }
        m_pretty += close;

        if (m_options.build_tree && !m_have_counts)
            m_counts[index] = count;
        m_tree += "</ul><span class=\"json-brace\">";
        m_tree += close;
        m_tree += "</span></details></li>";
        return true;
    }

    std::string_view m_source;
    Options m_options;
    Failure m_failure { Failure::Invalid };
    size_t m_position { 0 };
    std::string m_tree;
    std::string m_pretty;
    std::vector<size_t> m_counts;
    size_t m_next_container { 0 };
    bool m_have_counts { false };
};

}

Result render(std::string_view json, Options const& options)
{
    if (json.starts_with("\xEF\xBB\xBF"))
        json.remove_prefix(3);
    Renderer renderer(json, options);
    auto rendering = renderer.run();
    if (rendering.has_value())
        return { std::move(rendering), Failure::Invalid };
    return { {}, renderer.failure() };
}

std::optional<Rendering> render(std::string_view json)
{
    return render(json, Options {}).rendering;
}

}
