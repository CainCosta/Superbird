/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Superbird/Markdown.h>

#include <algorithm>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

namespace Superbird::Markdown {

namespace {

// Nesting deeper than this is rendered as plain text, so a hostile file can't exhaust the stack.
constexpr int max_nesting_depth = 32;

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool is_ascii_punctuation(char c)
{
    return (c >= '!' && c <= '/') || (c >= ':' && c <= '@') || (c >= '[' && c <= '`') || (c >= '{' && c <= '~');
}
bool is_alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }
bool is_alnum(char c) { return is_alpha(c) || is_digit(c); }
char to_lower(char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + 32) : c; }

std::string lowercase(std::string_view text)
{
    std::string out(text);
    for (auto& c : out)
        c = to_lower(c);
    return out;
}

bool starts_with_ci(std::string_view text, std::string_view prefix)
{
    if (text.size() < prefix.size())
        return false;
    for (size_t i = 0; i < prefix.size(); ++i) {
        if (to_lower(text[i]) != to_lower(prefix[i]))
            return false;
    }
    return true;
}

std::string_view trim(std::string_view text)
{
    while (!text.empty() && is_space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && is_space(text.back()))
        text.remove_suffix(1);
    return text;
}

std::string_view trim_end(std::string_view text)
{
    while (!text.empty() && is_space(text.back()))
        text.remove_suffix(1);
    return text;
}

bool is_blank(std::string_view line)
{
    for (char c : line) {
        if (!is_space(c))
            return false;
    }
    return true;
}

size_t indentation(std::string_view line)
{
    size_t i = 0;
    while (i < line.size() && line[i] == ' ')
        ++i;
    return i;
}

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

std::string escaped(std::string_view text)
{
    std::string out;
    append_escaped(out, text);
    return out;
}

std::string unescape_backslashes(std::string_view text)
{
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size() && is_ascii_punctuation(text[i + 1])) {
            out += text[++i];
            continue;
        }
        out += text[i];
    }
    return out;
}

// Spaces in a link destination would end it, so they are percent-encoded like GitHub does.
std::string encode_url(std::string_view url)
{
    std::string out;
    for (char c : url) {
        if (c == ' ')
            out += "%20";
        else
            out += c;
    }
    return out;
}

std::string normalize_label(std::string_view label)
{
    std::string out;
    bool in_space = false;
    for (char c : trim(label)) {
        if (is_space(c)) {
            in_space = true;
            continue;
        }
        if (in_space)
            out += ' ';
        in_space = false;
        out += to_lower(c);
    }
    return out;
}

// Length of an entity or numeric character reference at the start of text, or 0.
size_t entity_length(std::string_view text)
{
    if (text.size() < 3 || text[0] != '&')
        return 0;
    size_t i = 1;
    if (text[i] == '#') {
        ++i;
        bool hex = i < text.size() && (text[i] == 'x' || text[i] == 'X');
        if (hex)
            ++i;
        size_t start = i;
        while (i < text.size() && (hex ? (is_digit(text[i]) || (to_lower(text[i]) >= 'a' && to_lower(text[i]) <= 'f')) : is_digit(text[i])))
            ++i;
        if (i == start || i - start > (hex ? 6u : 7u))
            return 0;
    } else {
        size_t start = i;
        while (i < text.size() && is_alnum(text[i]))
            ++i;
        if (i == start || i - start > 32)
            return 0;
    }
    if (i < text.size() && text[i] == ';')
        return i + 1;
    return 0;
}

// Length of a raw HTML tag, closing tag or comment at the start of text, or 0.
size_t html_tag_length(std::string_view text)
{
    if (text.size() < 3 || text[0] != '<')
        return 0;
    if (text.substr(0, 4) == "<!--") {
        auto end = text.find("-->", 4);
        return end == std::string_view::npos ? 0 : end + 3;
    }
    size_t i = 1;
    bool closing = false;
    if (text[i] == '/') {
        closing = true;
        ++i;
    }
    if (i >= text.size() || !is_alpha(text[i]))
        return 0;
    while (i < text.size() && (is_alnum(text[i]) || text[i] == '-'))
        ++i;
    if (closing) {
        while (i < text.size() && is_space(text[i]))
            ++i;
        return (i < text.size() && text[i] == '>') ? i + 1 : 0;
    }
    while (true) {
        size_t before_space = i;
        while (i < text.size() && is_space(text[i]))
            ++i;
        if (i >= text.size())
            return 0;
        if (text[i] == '>')
            return i + 1;
        if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '>')
            return i + 2;
        if (i == before_space)
            return 0;
        if (!(is_alpha(text[i]) || text[i] == '_' || text[i] == ':'))
            return 0;
        while (i < text.size() && (is_alnum(text[i]) || text[i] == '_' || text[i] == '.' || text[i] == ':' || text[i] == '-'))
            ++i;
        size_t after_name = i;
        while (i < text.size() && is_space(text[i]))
            ++i;
        if (i < text.size() && text[i] == '=') {
            ++i;
            while (i < text.size() && is_space(text[i]))
                ++i;
            if (i >= text.size())
                return 0;
            if (text[i] == '"' || text[i] == '\'') {
                auto quote = text[i];
                auto end = text.find(quote, i + 1);
                if (end == std::string_view::npos)
                    return 0;
                i = end + 1;
            } else {
                size_t start = i;
                while (i < text.size() && !is_space(text[i]) && text[i] != '"' && text[i] != '\'' && text[i] != '=' && text[i] != '<' && text[i] != '>' && text[i] != '`')
                    ++i;
                if (i == start)
                    return 0;
            }
        } else {
            i = after_name;
        }
    }
}

struct LinkReference {
    std::string destination;
    std::optional<std::string> title;
};

using References = std::map<std::string, LinkReference>;

// A link destination and optional title, as found after "](" or "]:", and the number of bytes they used.
struct DestinationAndTitle {
    LinkReference link;
    size_t length { 0 };
};

std::optional<DestinationAndTitle> parse_destination_and_title(std::string_view text, bool inside_parentheses)
{
    DestinationAndTitle result;
    size_t i = 0;
    auto skip_space = [&] {
        while (i < text.size() && is_space(text[i]))
            ++i;
    };
    skip_space();
    if (i < text.size() && text[i] == '<') {
        auto end = i + 1;
        while (end < text.size() && text[end] != '>' && text[end] != '\n' && text[end] != '<') {
            if (text[end] == '\\' && end + 1 < text.size())
                ++end;
            ++end;
        }
        if (end >= text.size() || text[end] != '>')
            return {};
        result.link.destination = unescape_backslashes(text.substr(i + 1, end - i - 1));
        i = end + 1;
    } else {
        size_t start = i;
        int depth = 0;
        while (i < text.size() && !is_space(text[i]) && static_cast<unsigned char>(text[i]) >= 0x20) {
            if (text[i] == '\\' && i + 1 < text.size() && is_ascii_punctuation(text[i + 1])) {
                i += 2;
                continue;
            }
            if (text[i] == '(') {
                // Like cmark, give up on deeply nested parentheses, so runs of "[a](" can't go quadratic.
                if (++depth > 32)
                    return {};
            } else if (text[i] == ')') {
                if (depth == 0)
                    break;
                --depth;
            }
            ++i;
        }
        if (depth != 0)
            return {};
        if (i == start && !inside_parentheses)
            return {};
        result.link.destination = unescape_backslashes(text.substr(start, i - start));
    }
    size_t before_title = i;
    skip_space();
    if (i > before_title && i < text.size() && (text[i] == '"' || text[i] == '\'' || text[i] == '(')) {
        char close = text[i] == '(' ? ')' : text[i];
        auto end = i + 1;
        while (end < text.size() && text[end] != close) {
            if (text[end] == '\\' && end + 1 < text.size())
                ++end;
            ++end;
        }
        if (end < text.size()) {
            result.link.title = unescape_backslashes(text.substr(i + 1, end - i - 1));
            i = end + 1;
        } else {
            i = before_title;
        }
    } else {
        i = before_title;
    }
    skip_space();
    result.length = i;
    return result;
}

// Recognizes a one-line link reference definition: [label]: destination "title"
std::optional<std::pair<std::string, LinkReference>> parse_reference_definition(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3)
        return {};
    line.remove_prefix(indent);
    if (line.empty() || line[0] != '[')
        return {};
    size_t i = 1;
    while (i < line.size() && line[i] != ']') {
        if (line[i] == '[')
            return {};
        if (line[i] == '\\')
            ++i;
        ++i;
    }
    if (i >= line.size() || i + 1 >= line.size() || line[i + 1] != ':')
        return {};
    auto label = normalize_label(line.substr(1, i - 1));
    if (label.empty() || label[0] == '^')
        return {};
    auto rest = line.substr(i + 2);
    auto parsed = parse_destination_and_title(rest, false);
    if (!parsed.has_value() || parsed->link.destination.empty() || parsed->length != rest.size())
        return {};
    return std::pair { label, std::move(parsed->link) };
}

// ---------------------------------------------------------------------------------------------------------------------
// Inline content
// ---------------------------------------------------------------------------------------------------------------------

struct InlineNode {
    enum class Kind {
        Text,
        Html,
        Delimiter,
    };
    Kind kind { Kind::Text };
    std::string text;
    char delimiter { 0 };
    size_t count { 0 };
    size_t original_count { 0 };
    bool can_open { false };
    bool can_close { false };
    // A bracket that may still open a link: later text must not merge into it.
    bool is_bracket { false };
    // Opening tags in the order they matched; the innermost comes first, so they're written out in reverse.
    std::vector<std::string_view> open_tags {};
    std::string close_tags {};

    static InlineNode make(Kind kind, std::string text, bool is_bracket = false)
    {
        InlineNode node;
        node.kind = kind;
        node.text = std::move(text);
        node.is_bracket = is_bracket;
        return node;
    }
};

struct BracketOpener {
    size_t node_index;
    size_t source_position;
    bool is_image;
    bool active;
};

class InlineParser {
public:
    InlineParser(std::string_view source, References const& references, Options const& options)
        : m_source(source)
        , m_references(references)
        , m_options(options)
    {
    }

    std::string render()
    {
        parse();
        process_emphasis(0);
        return serialize(0, m_nodes.size());
    }

private:
    void add_text(std::string_view text)
    {
        if (!m_nodes.empty() && m_nodes.back().kind == InlineNode::Kind::Text && !m_nodes.back().is_bracket) {
            m_nodes.back().text += text;
            return;
        }
        m_nodes.push_back(InlineNode::make(InlineNode::Kind::Text, std::string(text)));
    }

    void add_html(std::string html)
    {
        m_nodes.push_back(InlineNode::make(InlineNode::Kind::Html, std::move(html)));
    }

    bool has_active_link_opener() const { return m_active_link_openers > 0; }

    void parse()
    {
        auto const& s = m_source;
        size_t i = 0;
        while (i < s.size()) {
            char c = s[i];
            switch (c) {
            case '\\':
                if (i + 1 < s.size() && s[i + 1] == '\n') {
                    add_html("<br />\n");
                    i += 2;
                    continue;
                }
                if (i + 1 < s.size() && is_ascii_punctuation(s[i + 1])) {
                    add_text(s.substr(i + 1, 1));
                    i += 2;
                    continue;
                }
                add_text("\\");
                ++i;
                continue;
            case '`': {
                size_t run = 0;
                while (i + run < s.size() && s[i + run] == '`')
                    ++run;
                auto close = find_backtick_run(i + run, run);
                if (!close.has_value()) {
                    add_text(s.substr(i, run));
                    i += run;
                    continue;
                }
                std::string code(s.substr(i + run, *close - i - run));
                for (auto& ch : code) {
                    if (ch == '\n')
                        ch = ' ';
                }
                if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ' && !is_blank(code))
                    code = code.substr(1, code.size() - 2);
                add_html("<code>" + escaped(code) + "</code>");
                i = *close + run;
                continue;
            }
            case '*':
            case '_':
            case '~': {
                size_t run = 0;
                while (i + run < s.size() && s[i + run] == c)
                    ++run;
                if (c == '~' && run > 2) {
                    add_text(s.substr(i, run));
                    i += run;
                    continue;
                }
                char before = i == 0 ? ' ' : s[i - 1];
                char after = i + run >= s.size() ? ' ' : s[i + run];
                bool left_flanking = !is_space(after) && (!is_ascii_punctuation(after) || is_space(before) || is_ascii_punctuation(before));
                bool right_flanking = !is_space(before) && (!is_ascii_punctuation(before) || is_space(after) || is_ascii_punctuation(after));
                auto node = InlineNode::make(InlineNode::Kind::Delimiter, {});
                node.delimiter = c;
                node.count = run;
                node.original_count = run;
                if (c == '_') {
                    node.can_open = left_flanking && (!right_flanking || is_ascii_punctuation(before));
                    node.can_close = right_flanking && (!left_flanking || is_ascii_punctuation(after));
                } else {
                    node.can_open = left_flanking;
                    node.can_close = right_flanking;
                }
                m_nodes.push_back(std::move(node));
                i += run;
                continue;
            }
            case '!':
                if (i + 1 < s.size() && s[i + 1] == '[') {
                    m_brackets.push_back({ m_nodes.size(), i + 2, true, true });
                    m_nodes.push_back(InlineNode::make(InlineNode::Kind::Text, "![", true));
                    i += 2;
                    continue;
                }
                add_text("!");
                ++i;
                continue;
            case '[':
                m_brackets.push_back({ m_nodes.size(), i + 1, false, true });
                ++m_active_link_openers;
                m_nodes.push_back(InlineNode::make(InlineNode::Kind::Text, "[", true));
                ++i;
                continue;
            case ']':
                i = close_bracket(i);
                continue;
            case '<': {
                if (auto length = autolink_length(s.substr(i)); length > 0) {
                    auto target = s.substr(i + 1, length - 2);
                    bool is_email = target.find(':') == std::string_view::npos;
                    auto href = is_email ? "mailto:" + std::string(target) : std::string(target);
                    add_html("<a href=\"" + escaped(href) + "\">" + escaped(target) + "</a>");
                    i += length;
                    continue;
                }
                // An unclosed comment would otherwise be searched to the end once per "<!--".
                bool unclosed_comment = s.substr(i).starts_with("<!--") && last_comment_end() < i + 4;
                if (auto length = unclosed_comment || !m_options.raw_html ? 0 : html_tag_length(s.substr(i)); length > 0) {
                    add_html(std::string(s.substr(i, length)));
                    i += length;
                    continue;
                }
                add_text("<");
                ++i;
                continue;
            }
            case '&':
                if (auto length = entity_length(s.substr(i)); length > 0) {
                    add_html(std::string(s.substr(i, length)));
                    i += length;
                    continue;
                }
                add_text("&");
                ++i;
                continue;
            case '\n': {
                bool hard = false;
                if (!m_nodes.empty() && m_nodes.back().kind == InlineNode::Kind::Text) {
                    auto& text = m_nodes.back().text;
                    size_t spaces = 0;
                    while (spaces < text.size() && text[text.size() - 1 - spaces] == ' ')
                        ++spaces;
                    hard = spaces >= 2;
                    text.resize(text.size() - spaces);
                }
                add_html(hard ? "<br />\n" : "\n");
                ++i;
                while (i < s.size() && s[i] == ' ')
                    ++i;
                continue;
            }
            default:
                break;
            }

            if ((c == 'h' || c == 'w' || c == 'H' || c == 'W') && (i == 0 || is_space(s[i - 1]) || s[i - 1] == '(' || s[i - 1] == '*' || s[i - 1] == '_' || s[i - 1] == '~') && !has_active_link_opener()) {
                if (auto length = bare_url_length(s.substr(i)); length > 0) {
                    auto url = s.substr(i, length);
                    auto href = starts_with_ci(url, "www.") ? "http://" + std::string(url) : std::string(url);
                    add_html("<a href=\"" + escaped(href) + "\">" + escaped(url) + "</a>");
                    i += length;
                    continue;
                }
            }

            size_t start = i;
            ++i;
            while (i < s.size() && !is_special(s[i]))
                ++i;
            add_text(s.substr(start, i - start));
        }
    }

    size_t last_comment_end()
    {
        if (!m_last_comment_end.has_value()) {
            auto position = m_source.rfind("-->");
            m_last_comment_end = position == std::string_view::npos ? 0 : position;
        }
        return *m_last_comment_end;
    }

    static bool is_special(char c)
    {
        switch (c) {
        case '\\':
        case '`':
        case '*':
        case '_':
        case '~':
        case '!':
        case '[':
        case ']':
        case '<':
        case '&':
        case '\n':
        case 'h':
        case 'H':
        case 'w':
        case 'W':
            return true;
        default:
            return false;
        }
    }

    std::optional<size_t> find_backtick_run(size_t from, size_t length)
    {
        // Index every backtick run by length once, so looking for closers stays fast however many runs there are.
        if (!m_backtick_runs.has_value()) {
            m_backtick_runs.emplace();
            for (size_t i = 0; i < m_source.size();) {
                if (m_source[i] != '`') {
                    ++i;
                    continue;
                }
                size_t run = 0;
                while (i + run < m_source.size() && m_source[i + run] == '`')
                    ++run;
                (*m_backtick_runs)[run].push_back(i);
                i += run;
            }
        }
        auto it = m_backtick_runs->find(length);
        if (it == m_backtick_runs->end())
            return {};
        auto position = std::lower_bound(it->second.begin(), it->second.end(), from);
        if (position == it->second.end())
            return {};
        return *position;
    }

    static size_t autolink_length(std::string_view text)
    {
        if (text.size() < 3 || text[0] != '<')
            return 0;
        // An autolink has no spaces or "<", so the search for its ">" stops at the first of those.
        size_t end = 1;
        while (end < text.size() && text[end] != '>' && text[end] != '<' && !is_space(text[end]))
            ++end;
        if (end >= text.size() || text[end] != '>')
            return 0;
        auto inner = text.substr(1, end - 1);
        if (inner.empty())
            return 0;
        for (char c : inner) {
            if (is_space(c) || c == '<' || static_cast<unsigned char>(c) < 0x20)
                return 0;
        }
        auto colon = inner.find(':');
        if (colon != std::string_view::npos && colon >= 2 && colon <= 32 && is_alpha(inner[0])) {
            for (size_t k = 1; k < colon; ++k) {
                if (!(is_alnum(inner[k]) || inner[k] == '+' || inner[k] == '.' || inner[k] == '-'))
                    return 0;
            }
            return end + 1;
        }
        auto at = inner.find('@');
        if (at != std::string_view::npos && at > 0 && at + 1 < inner.size() && inner.find('.', at) != std::string_view::npos) {
            for (char c : inner) {
                if (!(is_alnum(c) || c == '.' || c == '-' || c == '_' || c == '+' || c == '@'))
                    return 0;
            }
            return end + 1;
        }
        return 0;
    }

    static size_t bare_url_length(std::string_view text)
    {
        size_t prefix = 0;
        if (starts_with_ci(text, "https://"))
            prefix = 8;
        else if (starts_with_ci(text, "http://"))
            prefix = 7;
        else if (starts_with_ci(text, "www."))
            prefix = 4;
        else
            return 0;
        size_t i = prefix;
        while (i < text.size() && !is_space(text[i]) && text[i] != '<')
            ++i;
        // Trailing punctuation belongs to the sentence, not the link.
        while (i > prefix) {
            char last = text[i - 1];
            if (last == '?' || last == '!' || last == '.' || last == ',' || last == ':' || last == '*' || last == '_' || last == '~' || last == '\'' || last == '"') {
                --i;
                continue;
            }
            if (last == ')') {
                auto url = text.substr(0, i);
                auto opens = std::count(url.begin(), url.end(), '(');
                auto closes = std::count(url.begin(), url.end(), ')');
                if (closes > opens) {
                    --i;
                    continue;
                }
            }
            if (last == ';') {
                auto amp = text.substr(0, i).rfind('&');
                if (amp != std::string_view::npos && amp >= prefix) {
                    bool entity_like = true;
                    for (size_t k = amp + 1; k + 1 < i; ++k) {
                        if (!is_alnum(text[k]))
                            entity_like = false;
                    }
                    if (entity_like) {
                        i = amp;
                        continue;
                    }
                }
            }
            break;
        }
        if (i == prefix)
            return 0;
        // A domain needs at least one dot after the scheme.
        auto rest = text.substr(prefix, i - prefix);
        auto host = rest.substr(0, rest.find_first_of("/?#"));
        if (host.empty() || (prefix == 4 && host.find('.') == std::string_view::npos))
            return 0;
        return i;
    }

    // Handles a "]" at source position i, and returns where to continue.
    size_t close_bracket(size_t i)
    {
        if (m_brackets.empty()) {
            add_text("]");
            return i + 1;
        }
        auto opener = m_brackets.back();
        m_brackets.pop_back();
        if (opener.active && !opener.is_image)
            --m_active_link_openers;
        if (!opener.active) {
            add_text("]");
            return i + 1;
        }

        auto label_text = m_source.substr(opener.source_position, i - opener.source_position);
        // CommonMark caps link labels at 999 characters, which also keeps runs of brackets from going quadratic.
        bool label_fits = label_text.size() <= 999;
        std::optional<LinkReference> target;
        size_t next = i + 1;

        if (next < m_source.size() && m_source[next] == '(') {
            auto parsed = parse_destination_and_title(m_source.substr(next + 1), true);
            if (parsed.has_value() && next + 1 + parsed->length < m_source.size() && m_source[next + 1 + parsed->length] == ')') {
                target = std::move(parsed->link);
                next = next + 1 + parsed->length + 1;
            }
        }
        if (!target.has_value() && label_fits && next < m_source.size() && m_source[next] == '[') {
            auto end = m_source.find(']', next + 1);
            if (end != std::string_view::npos && end - next <= 1000) {
                auto ref_label = m_source.substr(next + 1, end - next - 1);
                auto key = normalize_label(ref_label.empty() ? label_text : ref_label);
                if (auto it = m_references.find(key); it != m_references.end()) {
                    target = it->second;
                    next = end + 1;
                }
            }
        }
        if (!target.has_value() && label_fits) {
            if (auto it = m_references.find(normalize_label(label_text)); it != m_references.end() && !label_text.empty()) {
                target = it->second;
                next = i + 1;
            }
        }
        if (!target.has_value()) {
            add_text("]");
            return i + 1;
        }

        process_emphasis(opener.node_index + 1);
        auto inner = serialize(opener.node_index + 1, m_nodes.size());
        m_nodes.resize(opener.node_index);

        std::string html;
        auto href = escaped(encode_url(target->destination));
        if (opener.is_image && m_options.images) {
            html = "<img src=\"" + href + "\" alt=\"" + escaped(strip_tags(inner)) + "\"";
            if (target->title.has_value())
                html += " title=\"" + escaped(*target->title) + "\"";
            html += " />";
        } else {
            html = "<a href=\"" + href + "\"";
            if (target->title.has_value())
                html += " title=\"" + escaped(*target->title) + "\"";
            html += ">" + inner + "</a>";
            // No links inside links: earlier link openers can't make links any more.
            // Every link opener before an inactive one is inactive already, so the walk stops there.
            for (auto it = m_brackets.rbegin(); it != m_brackets.rend(); ++it) {
                if (it->is_image)
                    continue;
                if (!it->active)
                    break;
                it->active = false;
            }
            m_active_link_openers = 0;
        }
        add_html(std::move(html));
        return next;
    }

    static std::string strip_tags(std::string_view html)
    {
        std::string out;
        bool in_tag = false;
        for (char c : html) {
            if (c == '<')
                in_tag = true;
            else if (c == '>')
                in_tag = false;
            else if (!in_tag)
                out += c;
        }
        // The text was escaped once already; undo that so the alt attribute isn't escaped twice.
        std::string decoded;
        for (size_t k = 0; k < out.size(); ++k) {
            auto rest = std::string_view(out).substr(k);
            if (rest.starts_with("&amp;")) {
                decoded += '&';
                k += 4;
            } else if (rest.starts_with("&lt;")) {
                decoded += '<';
                k += 3;
            } else if (rest.starts_with("&gt;")) {
                decoded += '>';
                k += 3;
            } else if (rest.starts_with("&quot;")) {
                decoded += '"';
                k += 5;
            } else {
                decoded += out[k];
            }
        }
        return decoded;
    }

    void process_emphasis(size_t bottom)
    {
        // The delimiters still in play, as a linked list over their node indices, so matched and spent delimiters
        // drop out of later searches.
        std::vector<size_t> delimiters;
        for (size_t k = bottom; k < m_nodes.size(); ++k) {
            if (m_nodes[k].kind == InlineNode::Kind::Delimiter)
                delimiters.push_back(k);
        }
        auto const count = static_cast<std::ptrdiff_t>(delimiters.size());
        std::vector<std::ptrdiff_t> previous(delimiters.size());
        std::vector<std::ptrdiff_t> next(delimiters.size());
        for (std::ptrdiff_t k = 0; k < count; ++k) {
            previous[k] = k - 1;
            next[k] = k + 1;
        }
        auto remove = [&](std::ptrdiff_t k) {
            if (previous[k] >= 0)
                next[previous[k]] = next[k];
            if (next[k] < count)
                previous[next[k]] = previous[k];
        };

        // Where a failed search for an opener stopped, per kind of closer, so the next search for the same kind
        // doesn't walk the same delimiters again. That keeps a line of unmatched delimiters linear.
        std::map<std::tuple<char, bool, size_t>, std::ptrdiff_t> openers_bottom;

        std::ptrdiff_t closer = 0;
        while (closer < count) {
            auto& close_node = m_nodes[delimiters[closer]];
            if (!close_node.can_close) {
                closer = next[closer];
                continue;
            }
            auto key = std::tuple { close_node.delimiter, close_node.can_open, close_node.delimiter == '~' ? close_node.count : close_node.original_count % 3 };
            std::ptrdiff_t stop = -1;
            if (auto it = openers_bottom.find(key); it != openers_bottom.end())
                stop = it->second;

            std::optional<std::ptrdiff_t> found;
            for (auto k = previous[closer]; k > stop; k = previous[k]) {
                auto& open_node = m_nodes[delimiters[k]];
                if (!open_node.can_open || open_node.delimiter != close_node.delimiter)
                    continue;
                if (close_node.delimiter == '~') {
                    if (open_node.count != close_node.count)
                        continue;
                } else if ((open_node.can_close || close_node.can_open)
                    && (open_node.original_count + close_node.original_count) % 3 == 0
                    && !(open_node.original_count % 3 == 0 && close_node.original_count % 3 == 0)) {
                    continue;
                }
                found = k;
                break;
            }

            if (!found.has_value()) {
                openers_bottom[key] = previous[closer];
                auto following = next[closer];
                if (!close_node.can_open)
                    remove(closer);
                closer = following;
                continue;
            }

            auto& open_node = m_nodes[delimiters[*found]];
            size_t use;
            std::string_view tag;
            if (close_node.delimiter == '~') {
                use = close_node.count;
                tag = "del";
            } else {
                use = (open_node.count >= 2 && close_node.count >= 2) ? 2 : 1;
                tag = use == 2 ? "strong" : "em";
            }
            open_node.count -= use;
            close_node.count -= use;
            open_node.open_tags.push_back(tag);
            close_node.close_tags += "</" + std::string(tag) + ">";

            // Delimiters between the pair can no longer match anything outside it.
            for (auto k = next[*found]; k != closer; k = next[k])
                remove(k);
            if (open_node.count == 0)
                remove(*found);
            if (close_node.count == 0) {
                auto following = next[closer];
                remove(closer);
                closer = following;
            }
        }
    }

    std::string serialize(size_t from, size_t to) const
    {
        std::string out;
        for (size_t k = from; k < to; ++k) {
            auto const& node = m_nodes[k];
            switch (node.kind) {
            case InlineNode::Kind::Text:
                append_escaped(out, node.text);
                break;
            case InlineNode::Kind::Html:
                out += node.text;
                break;
            case InlineNode::Kind::Delimiter:
                out += node.close_tags;
                out.append(node.count, node.delimiter);
                for (auto it = node.open_tags.rbegin(); it != node.open_tags.rend(); ++it) {
                    out += '<';
                    out += *it;
                    out += '>';
                }
                break;
            }
        }
        return out;
    }

    std::string_view m_source;
    References const& m_references;
    std::vector<InlineNode> m_nodes;
    std::vector<BracketOpener> m_brackets;
    std::optional<std::map<size_t, std::vector<size_t>>> m_backtick_runs;
    size_t m_active_link_openers { 0 };
    std::optional<size_t> m_last_comment_end;
    Options const& m_options;
};

std::string render_inline(std::string_view text, References const& references, Options const& options)
{
    return InlineParser(text, references, options).render();
}

// ---------------------------------------------------------------------------------------------------------------------
// Block structure
// ---------------------------------------------------------------------------------------------------------------------

struct Fence {
    char character;
    size_t length;
    size_t indent;
    std::string info;
};

std::optional<Fence> parse_fence_open(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3 || indent >= line.size())
        return {};
    char c = line[indent];
    if (c != '`' && c != '~')
        return {};
    size_t run = 0;
    while (indent + run < line.size() && line[indent + run] == c)
        ++run;
    if (run < 3)
        return {};
    auto info = trim(line.substr(indent + run));
    if (c == '`' && info.find('`') != std::string_view::npos)
        return {};
    return Fence { c, run, indent, unescape_backslashes(info) };
}

bool is_fence_close(std::string_view line, Fence const& fence)
{
    auto indent = indentation(line);
    if (indent > 3)
        return false;
    size_t run = 0;
    while (indent + run < line.size() && line[indent + run] == fence.character)
        ++run;
    return run >= fence.length && is_blank(line.substr(indent + run));
}

bool starts_blockquote(std::string_view line)
{
    auto indent = indentation(line);
    return indent <= 3 && indent < line.size() && line[indent] == '>';
}

bool is_thematic_break(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3)
        return false;
    char marker = 0;
    size_t count = 0;
    for (size_t i = indent; i < line.size(); ++i) {
        char c = line[i];
        if (c == ' ' || c == '\t')
            continue;
        if (c != '-' && c != '*' && c != '_')
            return false;
        if (marker == 0)
            marker = c;
        else if (c != marker)
            return false;
        ++count;
    }
    return count >= 3;
}

std::optional<std::pair<int, std::string_view>> parse_atx_heading(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3)
        return {};
    line.remove_prefix(indent);
    int level = 0;
    while (level < static_cast<int>(line.size()) && line[level] == '#')
        ++level;
    if (level == 0 || level > 6)
        return {};
    if (static_cast<size_t>(level) < line.size() && line[level] != ' ' && line[level] != '\t')
        return {};
    auto content = trim(line.substr(level));
    // An optional closing run of #s, preceded by a space.
    auto end = content.size();
    while (end > 0 && content[end - 1] == '#')
        --end;
    if (end == 0)
        content = {};
    else if (end < content.size() && (content[end - 1] == ' ' || content[end - 1] == '\t'))
        content = trim(content.substr(0, end));
    return std::pair { level, content };
}

std::optional<int> setext_underline_level(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3)
        return {};
    auto content = trim(line);
    if (content.empty())
        return {};
    char c = content[0];
    if (c != '=' && c != '-')
        return {};
    for (char ch : content) {
        if (ch != c)
            return {};
    }
    return c == '=' ? 1 : 2;
}

struct ListMarker {
    bool ordered;
    char character; // bullet, or '.' / ')' for ordered lists
    int start;
    size_t content_offset;
    bool empty;
};

std::optional<ListMarker> parse_list_marker(std::string_view line)
{
    auto indent = indentation(line);
    if (indent > 3 || indent >= line.size())
        return {};
    ListMarker marker {};
    size_t i = indent;
    char c = line[i];
    if (c == '-' || c == '+' || c == '*') {
        marker.ordered = false;
        marker.character = c;
        ++i;
    } else if (is_digit(c)) {
        size_t digits = 0;
        int value = 0;
        while (i < line.size() && is_digit(line[i]) && digits < 9) {
            value = value * 10 + (line[i] - '0');
            ++i;
            ++digits;
        }
        if (i >= line.size() || (line[i] != '.' && line[i] != ')'))
            return {};
        marker.ordered = true;
        marker.character = line[i];
        marker.start = value;
        ++i;
    } else {
        return {};
    }
    if (i < line.size() && line[i] != ' ' && line[i] != '\t')
        return {};
    auto rest = line.substr(i);
    marker.empty = is_blank(rest);
    size_t spaces = indentation(rest);
    if (marker.empty)
        marker.content_offset = i + 1;
    else if (spaces > 4)
        marker.content_offset = i + 1;
    else
        marker.content_offset = i + spaces;
    return marker;
}

// HTML block start condition, as in CommonMark. Returns 0 for none, else the block type.
int html_block_type(std::string_view line, bool interrupting_paragraph)
{
    auto indent = indentation(line);
    if (indent > 3)
        return 0;
    auto text = line.substr(indent);
    if (text.empty() || text[0] != '<')
        return 0;
    for (auto tag : { "<script", "<pre", "<style", "<textarea" }) {
        auto tag_view = std::string_view(tag);
        if (starts_with_ci(text, tag_view) && (text.size() == tag_view.size() || is_space(text[tag_view.size()]) || text[tag_view.size()] == '>'))
            return 1;
    }
    if (text.starts_with("<!--"))
        return 2;
    static constexpr std::string_view block_tags[] {
        "address", "article", "aside", "base", "basefont", "blockquote", "body", "caption", "center", "col",
        "colgroup", "dd", "details", "dialog", "dir", "div", "dl", "dt", "fieldset", "figcaption", "figure", "footer",
        "form", "frame", "frameset", "h1", "h2", "h3", "h4", "h5", "h6", "head", "header", "hr", "html", "iframe",
        "legend", "li", "link", "main", "menu", "menuitem", "nav", "noframes", "ol", "optgroup", "option", "p", "param",
        "search", "section", "summary", "table", "tbody", "td", "tfoot", "th", "thead", "title", "tr", "track", "ul"
    };
    size_t i = 1;
    if (i < text.size() && text[i] == '/')
        ++i;
    size_t name_start = i;
    while (i < text.size() && is_alnum(text[i]))
        ++i;
    auto name = lowercase(text.substr(name_start, i - name_start));
    if (!name.empty() && std::ranges::find(block_tags, std::string_view { name }) != std::end(block_tags)) {
        if (i == text.size() || is_space(text[i]) || text[i] == '>' || text.substr(i).starts_with("/>"))
            return 6;
    }
    if (interrupting_paragraph)
        return 0;
    auto tag_length = html_tag_length(text);
    if (tag_length > 0 && !text.starts_with("<!--") && is_blank(text.substr(tag_length)))
        return 7;
    return 0;
}

bool is_html_block_end(std::string_view line, int type)
{
    if (type == 1) {
        auto lower = lowercase(line);
        return std::ranges::any_of(std::initializer_list<std::string_view> { "</script>", "</pre>", "</style>", "</textarea>" },
            [&](auto tag) { return lower.find(tag) != std::string::npos; });
    }
    if (type == 2)
        return line.find("-->") != std::string_view::npos;
    return false;
}

std::vector<std::string> split_table_row(std::string_view line)
{
    auto row = trim(line);
    if (!row.empty() && row.front() == '|')
        row.remove_prefix(1);
    if (!row.empty() && row.back() == '|' && !(row.size() >= 2 && row[row.size() - 2] == '\\'))
        row.remove_suffix(1);
    std::vector<std::string> cells;
    std::string cell;
    bool in_code = false;
    for (size_t i = 0; i < row.size(); ++i) {
        char c = row[i];
        if (c == '\\' && i + 1 < row.size() && row[i + 1] == '|') {
            cell += '|';
            ++i;
            continue;
        }
        if (c == '`')
            in_code = !in_code;
        if (c == '|' && !in_code) {
            cells.emplace_back(trim(cell));
            cell.clear();
            continue;
        }
        cell += c;
    }
    cells.emplace_back(trim(cell));
    return cells;
}

std::optional<std::vector<std::string>> parse_table_delimiter_row(std::string_view line)
{
    if (indentation(line) > 3)
        return {};
    auto trimmed = trim(line);
    if (trimmed.empty() || trimmed.find('-') == std::string_view::npos)
        return {};
    auto cells = split_table_row(line);
    std::vector<std::string> alignments;
    for (auto const& cell : cells) {
        if (cell.empty())
            return {};
        bool left = cell.front() == ':';
        bool right = cell.back() == ':';
        auto dashes = std::string_view(cell).substr(left ? 1 : 0);
        if (right && !dashes.empty())
            dashes.remove_suffix(1);
        if (dashes.empty())
            return {};
        for (char c : dashes) {
            if (c != '-')
                return {};
        }
        if (left && right)
            alignments.emplace_back("center");
        else if (left)
            alignments.emplace_back("left");
        else if (right)
            alignments.emplace_back("right");
        else
            alignments.emplace_back();
    }
    // A single column needs a pipe somewhere, or every "---" line would start a table.
    if (alignments.size() == 1 && trimmed.find('|') == std::string_view::npos)
        return {};
    return alignments;
}

bool starts_table(std::vector<std::string> const& lines, size_t i)
{
    if (i + 1 >= lines.size() || lines[i].find('|') == std::string::npos || indentation(lines[i]) > 3)
        return false;
    auto alignments = parse_table_delimiter_row(lines[i + 1]);
    return alignments.has_value() && alignments->size() == split_table_row(lines[i]).size();
}

std::string slugify(std::string_view html)
{
    // The heading's text, without tags, with the few entities the inline renderer writes decoded.
    std::string text;
    bool in_tag = false;
    for (size_t i = 0; i < html.size(); ++i) {
        char c = html[i];
        if (c == '<') {
            in_tag = true;
            continue;
        }
        if (c == '>') {
            in_tag = false;
            continue;
        }
        if (in_tag)
            continue;
        if (c == '&') {
            auto length = entity_length(html.substr(i));
            if (length > 0) {
                i += length - 1;
                continue;
            }
        }
        text += c;
    }
    std::string slug;
    for (char c : trim(text)) {
        auto byte = static_cast<unsigned char>(c);
        if (byte >= 0x80 || is_alnum(c) || c == '-' || c == '_')
            slug += to_lower(c);
        else if (c == ' ')
            slug += '-';
    }
    return slug;
}

class BlockParser {
public:
    BlockParser(References const& references, std::map<std::string, int>& used_ids, Options const& options, References* collected_references = nullptr)
        : m_references(references)
        , m_used_ids(used_ids)
        , m_options(options)
        , m_collected_references(collected_references)
    {
    }

    std::string render(std::vector<std::string> const& lines, bool tight, int depth)
    {
        std::string out;
        size_t i = 0;
        auto const n = lines.size();
        while (i < n) {
            auto const& line = lines[i];
            if (is_blank(line)) {
                ++i;
                continue;
            }

            if (auto fence = parse_fence_open(line); fence.has_value()) {
                i = render_fenced_code(lines, i, *fence, out);
                continue;
            }

            if (auto heading = parse_atx_heading(line); heading.has_value()) {
                render_heading(heading->first, heading->second, out);
                ++i;
                continue;
            }

            if (is_thematic_break(line)) {
                out += "<hr />\n";
                ++i;
                continue;
            }

            if (starts_blockquote(line)) {
                i = render_blockquote(lines, i, depth, out);
                continue;
            }

            if (auto type = m_options.raw_html ? html_block_type(line, false) : 0; type != 0) {
                i = render_html_block(lines, i, type, out);
                continue;
            }

            if (auto marker = parse_list_marker(line); marker.has_value()) {
                i = render_list(lines, i, *marker, depth, out);
                continue;
            }

            if (indentation(line) >= 4) {
                i = render_indented_code(lines, i, out);
                continue;
            }

            if (starts_table(lines, i)) {
                i = render_table(lines, i, out);
                continue;
            }

            i = render_paragraph(lines, i, tight, out);
        }
        return out;
    }

private:
    bool interrupts_paragraph(std::vector<std::string> const& lines, size_t i) const
    {
        auto const& line = lines[i];
        if (is_blank(line))
            return true;
        if (parse_fence_open(line).has_value() || parse_atx_heading(line).has_value() || is_thematic_break(line))
            return true;
        if (starts_blockquote(line))
            return true;
        if (m_options.raw_html && html_block_type(line, true) != 0)
            return true;
        if (auto marker = parse_list_marker(line); marker.has_value() && !marker->empty && (!marker->ordered || marker->start == 1))
            return true;
        if (starts_table(lines, i))
            return true;
        return false;
    }

    size_t render_fenced_code(std::vector<std::string> const& lines, size_t i, Fence const& fence, std::string& out)
    {
        std::string code;
        size_t j = i + 1;
        for (; j < lines.size(); ++j) {
            if (is_fence_close(lines[j], fence)) {
                ++j;
                break;
            }
            std::string_view content = lines[j];
            auto strip = std::min(fence.indent, indentation(content));
            content.remove_prefix(strip);
            code += content;
            code += '\n';
        }
        auto language = fence.info.substr(0, fence.info.find_first_of(" \t"));
        out += "<pre><code";
        if (!language.empty())
            out += " class=\"language-" + escaped(language) + "\"";
        out += ">";
        append_escaped(out, code);
        out += "</code></pre>\n";
        return j;
    }

    void render_heading(int level, std::string_view content, std::string& out)
    {
        auto inner = inline_html(content);
        auto slug = slugify(inner);
        // Like GitHub, a repeated heading gets -1, -2 and so on, skipping any id that is already taken.
        std::string id = slug;
        if (!slug.empty()) {
            auto& uses = m_used_ids[slug];
            while (m_used_ids.contains(id) && (id != slug || uses > 0))
                id = slug + "-" + std::to_string(uses++);
            if (id == slug)
                ++uses;
            else
                m_used_ids.try_emplace(id, 1);
        }
        auto tag = "h" + std::to_string(level);
        out += "<" + tag;
        if (!id.empty())
            out += " id=\"" + escaped(id) + "\"";
        out += ">" + inner + "</" + tag + ">\n";
    }

    size_t render_blockquote(std::vector<std::string> const& lines, size_t i, int depth, std::string& out)
    {
        std::vector<std::string> inner;
        bool last_was_paragraph = false;
        size_t j = i;
        for (; j < lines.size(); ++j) {
            std::string_view line = lines[j];
            if (starts_blockquote(line)) {
                line.remove_prefix(indentation(line) + 1);
                if (!line.empty() && line[0] == ' ')
                    line.remove_prefix(1);
                inner.emplace_back(line);
                last_was_paragraph = !is_blank(line) && !parse_fence_open(line).has_value() && indentation(line) < 4;
                continue;
            }
            if (last_was_paragraph && !interrupts_paragraph(lines, j)) {
                inner.emplace_back(line);
                continue;
            }
            break;
        }
        out += "<blockquote>\n";
        if (depth >= max_nesting_depth)
            out += "<p>" + escaped(join(inner)) + "</p>\n";
        else
            out += render(inner, false, depth + 1);
        out += "</blockquote>\n";
        return j;
    }

    static std::string join(std::vector<std::string> const& lines)
    {
        std::string out;
        for (auto const& line : lines) {
            out += line;
            out += '\n';
        }
        return out;
    }

    size_t render_html_block(std::vector<std::string> const& lines, size_t i, int type, std::string& out)
    {
        size_t j = i;
        for (; j < lines.size(); ++j) {
            if (type >= 6 && is_blank(lines[j]))
                break;
            out += lines[j];
            out += '\n';
            if (type <= 2 && is_html_block_end(lines[j], type)) {
                ++j;
                break;
            }
        }
        return j;
    }

    size_t render_indented_code(std::vector<std::string> const& lines, size_t i, std::string& out)
    {
        std::vector<std::string_view> code;
        size_t j = i;
        for (; j < lines.size(); ++j) {
            std::string_view line = lines[j];
            if (is_blank(line)) {
                code.push_back(line.size() > 4 ? line.substr(4) : std::string_view {});
                continue;
            }
            if (indentation(line) < 4)
                break;
            code.push_back(line.substr(4));
        }
        while (!code.empty() && is_blank(code.back()))
            code.pop_back();
        out += "<pre><code>";
        for (auto line : code) {
            append_escaped(out, line);
            out += '\n';
        }
        out += "</code></pre>\n";
        return j;
    }

    size_t render_table(std::vector<std::string> const& lines, size_t i, std::string& out)
    {
        auto header = split_table_row(lines[i]);
        auto alignments = *parse_table_delimiter_row(lines[i + 1]);
        auto cell = [&](std::string_view tag, size_t column, std::string_view content) {
            out += "<" + std::string(tag);
            if (!alignments[column].empty())
                out += " align=\"" + alignments[column] + "\"";
            out += ">" + inline_html(content) + "</" + std::string(tag) + ">";
        };
        out += "<table>\n<thead>\n<tr>";
        for (size_t c = 0; c < header.size(); ++c)
            cell("th", c, header[c]);
        out += "</tr>\n</thead>\n";
        size_t j = i + 2;
        bool has_body = false;
        for (; j < lines.size(); ++j) {
            auto const& line = lines[j];
            if (is_blank(line) || interrupts_paragraph(lines, j))
                break;
            if (!has_body) {
                out += "<tbody>\n";
                has_body = true;
            }
            auto cells = split_table_row(line);
            out += "<tr>";
            for (size_t c = 0; c < header.size(); ++c)
                cell("td", c, c < cells.size() ? std::string_view(cells[c]) : std::string_view {});
            out += "</tr>\n";
        }
        if (has_body)
            out += "</tbody>\n";
        out += "</table>\n";
        return j;
    }

    size_t render_paragraph(std::vector<std::string> const& lines, size_t i, bool tight, std::string& out)
    {
        // Link reference definitions at the start of a paragraph were collected by a first pass over the blocks, so a
        // definition-like line in code or in the middle of a paragraph isn't one. Whatever follows them is looked at
        // afresh, since it may start a heading, list or other block.
        size_t after_definitions = i;
        for (; after_definitions < lines.size(); ++after_definitions) {
            auto definition = parse_reference_definition(lines[after_definitions]);
            if (!definition.has_value())
                break;
            if (m_collected_references)
                m_collected_references->try_emplace(std::move(definition->first), std::move(definition->second));
        }
        if (after_definitions > i)
            return after_definitions;

        std::string text;
        size_t j = i;
        for (; j < lines.size(); ++j) {
            if (j > i) {
                if (auto level = setext_underline_level(lines[j]); level.has_value()) {
                    render_heading(*level, trim(text), out);
                    return j + 1;
                }
                if (interrupts_paragraph(lines, j))
                    break;
                text += '\n';
            }
            auto line = std::string_view(lines[j]);
            line.remove_prefix(std::min(indentation(line), line.size()));
            text += line;
        }
        auto content = inline_html(trim_end(text));
        if (tight)
            out += content + "\n";
        else
            out += "<p>" + content + "</p>\n";
        return j;
    }

    struct ListItem {
        std::vector<std::string> lines;
        bool ends_with_blank { false };
        bool has_internal_blank { false };
        // Set for a task list item: whether it is checked.
        std::optional<bool> task;
    };

    size_t render_list(std::vector<std::string> const& lines, size_t i, ListMarker const& first_marker, int depth, std::string& out)
    {
        std::vector<ListItem> items;
        size_t j = i;
        while (j < lines.size()) {
            auto marker = parse_list_marker(lines[j]);
            if (!marker.has_value() || marker->ordered != first_marker.ordered || marker->character != first_marker.character || is_thematic_break(lines[j]))
                break;

            ListItem item;
            std::string_view first_line = lines[j];
            item.lines.emplace_back(marker->content_offset < first_line.size() ? first_line.substr(marker->content_offset) : std::string_view {});
            bool in_fence = parse_fence_open(item.lines.back()).has_value();
            bool previous_blank = marker->empty;
            bool has_nested_list = parse_list_marker(item.lines.back()).has_value();
            ++j;
            for (; j < lines.size(); ++j) {
                std::string_view line = lines[j];
                if (is_blank(line)) {
                    // An item can start with at most one blank line.
                    if (item.lines.size() == 1 && is_blank(item.lines[0]))
                        break;
                    item.lines.emplace_back();
                    previous_blank = true;
                    continue;
                }
                if (indentation(line) >= marker->content_offset) {
                    auto content = line.substr(marker->content_offset);
                    // A blank line before more of the item's own blocks makes the list loose. One between the items
                    // of a list nested in it only makes that nested list loose.
                    bool continues_nested_list = parse_list_marker(content).has_value() && has_nested_list;
                    // NB: An empty item's own first line is no blank line, so "-" then "  foo" stays tight.
                    bool after_empty_marker = item.lines.size() == 1 && is_blank(item.lines[0]);
                    if (previous_blank && !after_empty_marker && !in_fence && indentation(content) == 0 && !continues_nested_list)
                        item.has_internal_blank = true;
                    if (!in_fence && indentation(content) == 0 && parse_list_marker(content).has_value())
                        has_nested_list = true;
                    if (parse_fence_open(content).has_value())
                        in_fence = !in_fence;
                    item.lines.emplace_back(content);
                    previous_blank = false;
                    continue;
                }
                if (!previous_blank && !in_fence && !interrupts_paragraph(lines, j) && !parse_list_marker(line).has_value() && indentation(item.lines.back()) < 4) {
                    item.lines.emplace_back(line.substr(indentation(line)));
                    continue;
                }
                break;
            }
            while (!item.lines.empty() && is_blank(item.lines.back())) {
                // NB: Nor is it a blank line after an item that has nothing else, like the middle one of "* a", "*", "* b".
                if (item.lines.size() > 1)
                    item.ends_with_blank = true;
                item.lines.pop_back();
            }
            items.push_back(std::move(item));
        }

        bool loose = false;
        for (size_t k = 0; k < items.size(); ++k) {
            if (items[k].has_internal_blank || (items[k].ends_with_blank && k + 1 < items.size()))
                loose = true;
        }

        bool has_tasks = false;
        for (auto& item : items) {
            if (item.lines.empty())
                continue;
            auto& head = item.lines[0];
            if (head.size() >= 3 && head[0] == '[' && head[2] == ']' && (head.size() == 3 || head[3] == ' ' || head[3] == '\t')
                && (head[1] == ' ' || head[1] == 'x' || head[1] == 'X')) {
                item.task = head[1] != ' ';
                head = head.size() > 4 ? head.substr(4) : std::string {};
                has_tasks = true;
            }
        }

        std::string tag = first_marker.ordered ? "ol" : "ul";
        out += "<" + tag;
        if (first_marker.ordered && first_marker.start != 1)
            out += " start=\"" + std::to_string(first_marker.start) + "\"";
        if (has_tasks)
            out += " class=\"contains-task-list\"";
        out += ">\n";
        for (auto const& item : items) {
            if (item.task.has_value()) {
                out += "<li class=\"task-list-item\"><input type=\"checkbox\" disabled=\"\"";
                if (*item.task)
                    out += " checked=\"\"";
                out += " /> ";
            } else {
                out += "<li>";
            }
            if (depth >= max_nesting_depth) {
                append_escaped(out, join(item.lines));
            } else {
                auto inner = render(item.lines, !loose, depth + 1);
                while (!inner.empty() && inner.back() == '\n')
                    inner.pop_back();
                if (loose)
                    out += "\n";
                out += inner;
                if (loose)
                    out += "\n";
            }
            out += "</li>\n";
        }
        out += "</" + tag + ">\n";
        return j;
    }

    // The pass that collects definitions only needs the blocks, so it skips the inline work.
    std::string inline_html(std::string_view text)
    {
        if (m_collected_references)
            return {};
        return render_inline(text, m_references, m_options);
    }

    References const& m_references;
    std::map<std::string, int>& m_used_ids;
    Options const& m_options;
    References* m_collected_references { nullptr };
};

std::vector<std::string> split_lines(std::string_view text)
{
    if (text.starts_with("\xEF\xBB\xBF"))
        text.remove_prefix(3);
    std::vector<std::string> lines;
    std::string current;
    size_t column = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (c == '\r' || c == '\n') {
            if (c == '\r' && i + 1 < text.size() && text[i + 1] == '\n')
                ++i;
            lines.push_back(std::move(current));
            current.clear();
            column = 0;
            continue;
        }
        if (c == '\t') {
            auto spaces = 4 - (column % 4);
            current.append(spaces, ' ');
            column += spaces;
            continue;
        }
        if (c == '\0') {
            current += "\xEF\xBF\xBD";
            ++column;
            continue;
        }
        current += c;
        ++column;
    }
    if (!current.empty())
        lines.push_back(std::move(current));
    return lines;
}

}

std::string to_html(std::string_view markdown, Options const& options)
{
    auto lines = split_lines(markdown);

    std::string out;
    size_t first = 0;

    // YAML front matter, as GitHub shows it: set apart at the top instead of read as a heading.
    if (options.front_matter && !lines.empty() && trim_end(lines[0]) == "---") {
        for (size_t i = 1; i < lines.size() && i < 500; ++i) {
            auto line = trim_end(lines[i]);
            if (line == "---" || line == "...") {
                if (i > 1) {
                    out += "<pre class=\"front-matter\"><code>";
                    for (size_t k = 1; k < i; ++k) {
                        append_escaped(out, lines[k]);
                        out += '\n';
                    }
                    out += "</code></pre>\n";
                    first = i + 1;
                }
                break;
            }
            if (line.find(':') == std::string_view::npos && !is_blank(line) && !line.starts_with(" ") && !line.starts_with("-") && !line.starts_with("#"))
                break;
        }
    }

    std::vector<std::string> body(lines.begin() + static_cast<std::ptrdiff_t>(first), lines.end());
    // Definitions are found where the block structure puts them (at the start of a paragraph, in any container), and
    // apply to the whole document, so they're collected in a first pass that renders nothing.
    References references;
    {
        References const no_references;
        std::map<std::string, int> unused_ids;
        (void)BlockParser(no_references, unused_ids, options, &references).render(body, false, 0);
    }
    std::map<std::string, int> used_ids;
    out += BlockParser(references, used_ids, options).render(body, false, 0);
    return out;
}

}
