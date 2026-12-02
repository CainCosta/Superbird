/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/AsciiCase.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageInspect.h>
#include <UI/Qt/Superbird/Modules/ReaderView/HtmlTree.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace Superbird::Ai {

using Reader::Node;

namespace {

constexpr size_t OUTLINE_LINE_LIMIT = 160;
constexpr size_t TEXT_PREVIEW_LENGTH = 60;
constexpr size_t ATTRIBUTE_PREVIEW_LENGTH = 80;
// How long an answer about declared style may be.
constexpr size_t DECLARED_STYLE_LIMIT = 40'000;

std::string lower(std::string_view text)
{
    std::string out(text);
    for (auto& character : out)
        character = ascii_lower_byte(character);
    return out;
}

std::string trim(std::string_view text)
{
    size_t start = 0, end = text.size();
    while (start < end && is_ascii_space_byte(text[start]))
        ++start;
    while (end > start && is_ascii_space_byte(text[end - 1]))
        --end;
    return std::string(text.substr(start, end - start));
}

// The words of a class attribute, split at whitespace.
std::vector<std::string_view> class_names(std::string_view classes)
{
    std::vector<std::string_view> names;
    size_t at = 0;
    while (at < classes.size()) {
        while (at < classes.size() && is_ascii_space_byte(classes[at]))
            ++at;
        auto start = at;
        while (at < classes.size() && !is_ascii_space_byte(classes[at]))
            ++at;
        if (at > start)
            names.push_back(classes.substr(start, at - start));
    }
    return names;
}

// MARK: Selectors

struct Simple {
    enum class Kind : uint8_t { Tag, Id, Class, Attribute };
    Kind kind { Kind::Tag };
    std::string name;
    // For an attribute: "", "=", "~=", "|=", "^=", "$=" or "*=".
    std::string op;
    std::string value;
    bool ignore_case { false };
};

struct Compound {
    // The relation to the compound before it: ' ', '>', '+' or '~'.
    char combinator { ' ' };
    std::vector<Simple> parts;
};

using Complex = std::vector<Compound>;

bool is_name_character(char c)
{
    return is_ascii_alnum_byte(c) || c == '-' || c == '_' || static_cast<unsigned char>(c) >= 0x80;
}

std::string read_name(std::string_view text, size_t& at)
{
    std::string name;
    while (at < text.size()) {
        if (text[at] == '\\') {
            // NB: A backslash at the very end escapes nothing; it is passed over so the reading always moves on.
            if (at + 1 < text.size())
                name += text[at + 1];
            at = std::min(at + 2, text.size());
        } else if (is_name_character(text[at])) {
            name += text[at++];
        } else {
            break;
        }
    }
    return name;
}

// A selector with parts this reader does not match, such as :hover or :nth-child(), has an error instead.
std::optional<Complex> parse_complex(std::string_view text, std::string& error)
{
    Complex result;
    size_t at = 0;
    char pending = ' ';
    bool have_compound = false;
    auto skip_space = [&] {
        bool skipped = false;
        while (at < text.size() && is_ascii_space_byte(text[at])) {
            ++at;
            skipped = true;
        }
        return skipped;
    };
    skip_space();
    while (at < text.size()) {
        Compound compound;
        compound.combinator = pending;
        bool any = false;
        while (at < text.size() && !is_ascii_space_byte(text[at]) && !std::string_view(">+~,").contains(text[at])) {
            char c = text[at];
            if (c == '*') {
                ++at;
                any = true;
            } else if (c == '#' || c == '.') {
                ++at;
                auto name = read_name(text, at);
                if (name.empty()) {
                    error = "The selector is not valid.";
                    return std::nullopt;
                }
                compound.parts.push_back({ c == '#' ? Simple::Kind::Id : Simple::Kind::Class, name, {}, {}, false });
                any = true;
            } else if (c == '[') {
                auto close = text.find(']', at);
                if (close == std::string_view::npos) {
                    error = "The selector is not valid: a [ is not closed.";
                    return std::nullopt;
                }
                auto inside = text.substr(at + 1, close - at - 1);
                at = close + 1;
                size_t position = 0;
                while (position < inside.size() && is_ascii_space_byte(inside[position]))
                    ++position;
                Simple simple;
                simple.kind = Simple::Kind::Attribute;
                simple.name = lower(read_name(inside, position));
                while (position < inside.size() && is_ascii_space_byte(inside[position]))
                    ++position;
                if (position < inside.size()) {
                    for (std::string_view op : { "~=", "|=", "^=", "$=", "*=", "=" }) {
                        if (inside.substr(position).starts_with(op)) {
                            simple.op = std::string(op);
                            position += op.size();
                            break;
                        }
                    }
                    if (simple.op.empty()) {
                        error = "The selector is not valid.";
                        return std::nullopt;
                    }
                    auto value = trim(inside.substr(position));
                    if (value.size() >= 3 && (value.ends_with(" i") || value.ends_with(" I"))) {
                        simple.ignore_case = true;
                        value = trim(value.substr(0, value.size() - 2));
                    }
                    if (value.size() >= 2 && (value.front() == '"' || value.front() == '\'') && value.back() == value.front())
                        value = value.substr(1, value.size() - 2);
                    simple.value = value;
                }
                if (simple.name.empty()) {
                    error = "The selector is not valid.";
                    return std::nullopt;
                }
                // NB: Matching on what a field or a meta tag holds would let an AI learn it a character at a time from
                //     whether anything matches (a prefilled password, a hidden token), so only their presence can be asked.
                if (!simple.op.empty() && (simple.name == "value" || simple.name == "content")) {
                    error = "Selectors cannot test what a value or content attribute holds; use [value] or [content] alone, or another attribute.";
                    return std::nullopt;
                }
                compound.parts.push_back(std::move(simple));
                any = true;
            } else if (c == ':') {
                error = "This reader cannot match pseudo-classes or pseudo-elements such as :hover or ::before. Use tags, ids, classes and attributes.";
                return std::nullopt;
            } else if (is_name_character(c) || c == '\\') {
                auto name = read_name(text, at);
                if (name.empty()) {
                    error = "The selector is not valid.";
                    return std::nullopt;
                }
                compound.parts.insert(compound.parts.begin(), { Simple::Kind::Tag, lower(name), {}, {}, false });
                any = true;
            } else {
                error = "The selector is not valid.";
                return std::nullopt;
            }
        }
        if (!any) {
            error = "The selector is not valid.";
            return std::nullopt;
        }
        result.push_back(std::move(compound));
        have_compound = true;
        pending = ' ';
        bool spaced = skip_space();
        if (at < text.size() && std::string_view(">+~").contains(text[at])) {
            pending = text[at++];
            skip_space();
            if (at >= text.size()) {
                error = "The selector is not valid: it ends with a combinator.";
                return std::nullopt;
            }
        } else if (at < text.size() && text[at] == ',') {
            error = "The selector is not valid.";
            return std::nullopt;
        } else if (spaced) {
            pending = ' ';
        }
    }
    if (!have_compound) {
        error = "The selector is empty.";
        return std::nullopt;
    }
    return result;
}

// Splits at commas that are not inside brackets, parentheses or quotes.
std::vector<std::string> split_top_level(std::string_view text, char separator)
{
    std::vector<std::string> pieces;
    std::string current;
    int depth = 0;
    char quote = 0;
    for (size_t i = 0; i < text.size(); ++i) {
        char c = text[i];
        if (quote) {
            current += c;
            if (c == '\\' && i + 1 < text.size())
                current += text[++i];
            else if (c == quote)
                quote = 0;
            continue;
        }
        if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '(' || c == '[') {
            ++depth;
        } else if (c == ')' || c == ']') {
            --depth;
        } else if (c == separator && depth <= 0) {
            pieces.push_back(current);
            current.clear();
            continue;
        }
        current += c;
    }
    pieces.push_back(current);
    return pieces;
}

std::optional<std::vector<Complex>> parse_selector_list(std::string_view text, std::string& error)
{
    std::vector<Complex> list;
    for (auto const& piece : split_top_level(text, ',')) {
        auto parsed = parse_complex(piece, error);
        if (!parsed)
            return std::nullopt;
        list.push_back(std::move(*parsed));
    }
    return list;
}

bool matches_simple(Node const& element, Simple const& simple)
{
    switch (simple.kind) {
    case Simple::Kind::Tag:
        return element.name == simple.name;
    case Simple::Kind::Id: {
        auto id = element.attribute("id");
        return id && *id == simple.name;
    }
    case Simple::Kind::Class: {
        auto classes = element.attribute("class");
        if (!classes)
            return false;
        auto names = class_names(*classes);
        return std::find(names.begin(), names.end(), simple.name) != names.end();
    }
    case Simple::Kind::Attribute: {
        auto found = element.attribute(simple.name);
        if (!found)
            return false;
        if (simple.op.empty())
            return true;
        auto actual = simple.ignore_case ? lower(*found) : std::string(*found);
        auto wanted = simple.ignore_case ? lower(simple.value) : simple.value;
        if (simple.op == "=")
            return actual == wanted;
        if (simple.op == "^=")
            return !wanted.empty() && actual.starts_with(wanted);
        if (simple.op == "$=")
            return !wanted.empty() && actual.ends_with(wanted);
        if (simple.op == "*=")
            return !wanted.empty() && actual.find(wanted) != std::string::npos;
        if (simple.op == "|=")
            return actual == wanted || actual.starts_with(wanted + "-");
        if (simple.op == "~=") {
            size_t at = 0;
            while ((at = actual.find(wanted, at)) != std::string::npos) {
                bool before = at == 0 || is_ascii_space_byte(actual[at - 1]);
                bool after = at + wanted.size() == actual.size() || is_ascii_space_byte(actual[at + wanted.size()]);
                if (before && after && !wanted.empty())
                    return true;
                ++at;
            }
        }
        return false;
    }
    }
    return false;
}

Node const* parent_element(Node const& node)
{
    return node.parent && node.parent->is_element() ? node.parent : nullptr;
}

Node const* previous_element(Node const& node)
{
    if (!node.parent)
        return nullptr;
    Node const* previous = nullptr;
    for (auto const& child : node.parent->children) {
        if (child.get() == &node)
            return previous;
        if (child->is_element())
            previous = child.get();
    }
    return nullptr;
}

bool matches_from(Node const& element, Complex const& complex, size_t index)
{
    for (auto const& simple : complex[index].parts) {
        if (!matches_simple(element, simple))
            return false;
    }
    if (index == 0)
        return true;
    switch (complex[index].combinator) {
    case '>': {
        auto const* parent = parent_element(element);
        return parent && matches_from(*parent, complex, index - 1);
    }
    case '+': {
        auto const* previous = previous_element(element);
        return previous && matches_from(*previous, complex, index - 1);
    }
    case '~': {
        for (auto const* previous = previous_element(element); previous; previous = previous_element(*previous)) {
            if (matches_from(*previous, complex, index - 1))
                return true;
        }
        return false;
    }
    default:
        for (auto const* ancestor = parent_element(element); ancestor; ancestor = parent_element(*ancestor)) {
            if (matches_from(*ancestor, complex, index - 1))
                return true;
        }
        return false;
    }
}

bool matches_any(Node const& element, std::vector<Complex> const& list)
{
    return std::any_of(list.begin(), list.end(), [&](auto const& complex) { return matches_from(element, complex, complex.size() - 1); });
}

Node const* find_first_match(Node const& node, std::vector<Complex> const& list)
{
    for (auto const& child : node.children) {
        if (!child->is_element())
            continue;
        if (matches_any(*child, list))
            return child.get();
        if (auto const* deeper = find_first_match(*child, list))
            return deeper;
    }
    return nullptr;
}

bool is_password_field(Node const& element)
{
    auto type = element.attribute("type");
    return element.name == "input" && type && lower(*type) == "password";
}

std::string describe(Node const& element)
{
    std::string text = element.name;
    if (auto id = element.attribute("id"); id && !id->empty())
        text += "#" + std::string(*id);
    if (auto classes = element.attribute("class")) {
        auto names = class_names(*classes);
        for (size_t index = 0; index < names.size() && index < 6; ++index)
            text += "." + std::string(names[index]);
    }
    return text;
}

std::string shorten(std::string text, size_t limit)
{
    if (text.size() > limit) {
        // Step back off a UTF-8 continuation byte so the cut never splits a character.
        while (limit > 0 && (static_cast<unsigned char>(text[limit]) & 0xC0) == 0x80)
            --limit;
        text = text.substr(0, limit) + "...";
    }
    return text;
}

bool is_skipped_in_outline(Node const& element)
{
    return element.name == "script" || element.name == "style" || element.name == "noscript" || element.name == "template" || element.name == "link" || element.name == "meta";
}

void outline_element(Node const& element, int level, int depth, std::vector<std::string>& lines)
{
    if (lines.size() >= OUTLINE_LINE_LIMIT)
        return;
    std::string line(static_cast<size_t>(level) * 2, ' ');
    line += describe(element);
    if (is_password_field(element)) {
        line += " [password field]";
    } else if (element.name == "iframe" || element.name == "frame") {
        // NB: A frame's document is a page of its own, which neither this outline nor read_page goes into.
        auto src = element.attribute("src");
        line += " [iframe boundary: its page is not included" + (src && !src->empty() ? "; open " + shorten(std::string(*src), ATTRIBUTE_PREVIEW_LENGTH) + " in a tab to read it" : std::string()) + "]";
    } else {
        // NB: "value" is not on this list, so what a field holds never reaches an AI.
        for (std::string_view name : { "role", "type", "name", "aria-label", "href", "src", "alt", "placeholder", "data-testid" }) {
            if (auto value = element.attribute(name); value && !value->empty())
                line += " " + std::string(name) + "=\"" + shorten(std::string(*value), ATTRIBUTE_PREVIEW_LENGTH) + "\"";
        }
        if (element.name != "input" && element.name != "textarea" && element.name != "select" && !element.has_attribute("contenteditable")) {
            std::string own;
            for (auto const& child : element.children) {
                if (child->is_text())
                    own += child->text;
            }
            std::string collapsed;
            for (char c : own) {
                if (is_ascii_space_byte(c)) {
                    if (!collapsed.empty() && collapsed.back() != ' ')
                        collapsed += ' ';
                } else {
                    collapsed += c;
                }
            }
            collapsed = trim(collapsed);
            if (!collapsed.empty())
                line += " \"" + shorten(collapsed, TEXT_PREVIEW_LENGTH) + "\"";
        }
    }
    lines.push_back(std::move(line));
    size_t children = 0;
    for (auto const& child : element.children) {
        if (child->is_element() && !is_skipped_in_outline(*child))
            ++children;
    }
    if (level + 1 >= depth) {
        if (children)
            lines.push_back(std::string(static_cast<size_t>(level + 1) * 2, ' ') + "(" + std::to_string(children) + " more inside)");
        return;
    }
    for (auto const& child : element.children) {
        if (child->is_element() && !is_skipped_in_outline(*child))
            outline_element(*child, level + 1, depth, lines);
    }
}

// MARK: Style rules

struct DeclaredRule {
    std::string context;
    std::string selector;
    std::string body;
};

std::string without_comments(std::string_view css)
{
    std::string out;
    for (size_t i = 0; i < css.size(); ++i) {
        if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            auto end = css.find("*/", i + 2);
            if (end == std::string_view::npos)
                break;
            i = end + 1;
        } else {
            out += css[i];
        }
    }
    return out;
}

// The index of the } that closes the block whose { is at `open`, or the end of the text.
size_t closing_brace(std::string_view css, size_t open)
{
    int depth = 0;
    char quote = 0;
    for (size_t i = open; i < css.size(); ++i) {
        char c = css[i];
        if (quote) {
            if (c == '\\')
                ++i;
            else if (c == quote)
                quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}' && --depth == 0) {
            return i;
        }
    }
    return css.size();
}

void collect_rules(std::string_view css, std::string const& context, Node const& element, std::vector<DeclaredRule>& out, int level = 0)
{
    size_t at = 0;
    while (at < css.size() && level < 8) {
        auto open = css.find('{', at);
        auto semicolon = css.find(';', at);
        if (semicolon != std::string_view::npos && (open == std::string_view::npos || semicolon < open)) {
            at = semicolon + 1;
            continue;
        }
        if (open == std::string_view::npos)
            return;
        auto prelude = trim(css.substr(at, open - at));
        auto close = closing_brace(css, open);
        auto body = css.substr(open + 1, close > open ? close - open - 1 : 0);
        at = close + 1;
        if (prelude.starts_with("@")) {
            auto name_end = prelude.find_first_of(" (");
            auto name = lower(prelude.substr(1, name_end == std::string::npos ? std::string::npos : name_end - 1));
            if (name == "media" || name == "supports" || name == "layer" || name == "container")
                collect_rules(body, context.empty() ? prelude : context + " " + prelude, element, out, level + 1);
            continue;
        }
        auto selectors = split_top_level(prelude, ',');
        auto matched = std::any_of(selectors.begin(), selectors.end(), [&](auto const& selector) {
            std::string ignored;
            auto parsed = parse_complex(selector, ignored);
            return parsed && matches_from(element, *parsed, parsed->size() - 1);
        });
        if (matched)
            out.push_back({ context, prelude, trim(body) });
    }
}

void collect_style_text(Node const& node, std::string& css)
{
    for (auto const& child : node.children) {
        if (!child->is_element())
            continue;
        if (child->name == "style") {
            for (auto const& text : child->children) {
                if (text->is_text())
                    css += text->text + "\n";
            }
        } else if (child->name != "template") {
            collect_style_text(*child, css);
        }
    }
}

std::vector<std::string> split_declarations(std::string_view body)
{
    std::vector<std::string> out;
    for (auto const& piece : split_top_level(body, ';')) {
        auto text = trim(piece);
        if (!text.empty())
            out.push_back(std::move(text));
    }
    return out;
}

std::string declaration_name(std::string const& declaration)
{
    auto colon = declaration.find(':');
    return lower(trim(declaration.substr(0, colon)));
}

}

PageInspector::PageInspector(std::string_view html)
    : m_document(Reader::parse_html(html))
{
}

PageInspector::~PageInspector() = default;

PageInspector::Answer PageInspector::outline(std::string_view selector, int depth) const
{
    depth = std::clamp(depth, 1, 6);
    Node const* start = nullptr;
    if (trim(selector).empty()) {
        start = m_document->find_first("body");
        if (!start)
            return { {}, "The page has no body to show." };
    } else {
        std::string error;
        auto list = parse_selector_list(selector, error);
        if (!list)
            return { {}, error };
        start = find_first_match(*m_document, *list);
        if (!start)
            return { {}, "Nothing on the page matches " + std::string(selector) + "." };
    }
    std::vector<std::string> lines;
    outline_element(*start, 0, depth, lines);
    std::string text;
    for (auto const& line : lines)
        text += line + "\n";
    if (lines.size() >= OUTLINE_LINE_LIMIT)
        text += "(cut off; give a narrower selector)\n";
    return { text, {} };
}

static void escape_html_into(std::string& out, std::string_view text, bool in_attribute)
{
    for (char c : text) {
        if (c == '&')
            out += "&amp;";
        else if (c == '<')
            out += "&lt;";
        else if (c == '>')
            out += "&gt;";
        else if (c == '"' && in_attribute)
            out += "&quot;";
        else
            out += c;
    }
}

static bool is_void_element(std::string_view name)
{
    for (std::string_view tag : { "area", "base", "br", "col", "embed", "hr", "img", "input", "link", "meta", "source", "track", "wbr" }) {
        if (name == tag)
            return true;
    }
    return false;
}

static void serialize_html(Node const& node, std::string& out, size_t limit, int nesting = 0)
{
    if (out.size() > limit || nesting > 200)
        return;
    if (node.type == Node::Type::Text) {
        escape_html_into(out, node.text, false);
        return;
    }
    if (node.type == Node::Type::Comment)
        return;
    if (node.type == Node::Type::Document) {
        for (auto const& child : node.children)
            serialize_html(*child, out, limit, nesting + 1);
        return;
    }
    out += "<" + node.name;
    for (auto const& [name, value] : node.attributes) {
        // NB: What a field holds never reaches an AI, whatever the field is.
        if (name == "value" && (node.name == "input" || node.name == "textarea" || node.name == "select" || node.name == "button"))
            continue;
        out += " " + name + "=\"";
        escape_html_into(out, value, true);
        out += "\"";
    }
    out += ">";
    if (is_void_element(node.name))
        return;
    if (node.name == "textarea" || (node.name == "script" && !node.has_attribute("src"))) {
        out += node.name == "script" ? "/* inline script left out */" : "";
    } else if (node.name == "iframe" || node.name == "frame") {
        out += "<!-- iframe boundary: its page is not included -->";
    } else {
        for (auto const& child : node.children)
            serialize_html(*child, out, limit, nesting + 1);
    }
    out += "</" + node.name + ">";
}

PageInspector::Answer PageInspector::html(std::string_view selector, size_t limit) const
{
    Node const* start = m_document.get();
    if (!trim(selector).empty()) {
        std::string error;
        auto list = parse_selector_list(selector, error);
        if (!list)
            return { {}, error };
        start = find_first_match(*m_document, *list);
        if (!start)
            return { {}, "Nothing on the page matches " + std::string(selector) + "." };
    }
    std::string out;
    serialize_html(*start, out, limit);
    if (out.size() > limit)
        out = shorten(std::move(out), limit) + "\n(cut off; give a narrower selector)";
    return { out, {} };
}

std::string PageInspector::layout_fingerprint() const
{
    std::string text;
    auto add_element = [&](Node const* element, std::string_view label) {
        if (!element)
            return;
        text += std::string(label) + ":";
        if (auto classes = element->attribute("class"); classes && !trim(*classes).empty())
            text += " class=\"" + shorten(trim(*classes), 200) + "\"";
        size_t data_count = 0;
        for (auto const& [name, value] : element->attributes) {
            if (name.starts_with("data-") && data_count++ < 6)
                text += " " + name + "=\"" + shorten(value, 40) + "\"";
        }
        text += "\n";
    };
    add_element(m_document->find_first("html"), "html");
    add_element(m_document->find_first("body"), "body");
    std::vector<std::string> landmarks;
    auto visit = [&](auto&& self, Node const& node, int nesting) -> void {
        if (landmarks.size() >= 12 || nesting > 60)
            return;
        if (node.is_element()) {
            auto role = node.attribute("role");
            bool is_landmark = node.name == "header" || node.name == "nav" || node.name == "main" || node.name == "aside" || node.name == "footer"
                || (role && (*role == "banner" || *role == "navigation" || *role == "main" || *role == "complementary" || *role == "contentinfo"));
            if (is_landmark) {
                auto line = node.name;
                if (role && !role->empty())
                    line += "[role=" + std::string(*role) + "]";
                if (auto id = node.attribute("id"); id && !id->empty())
                    line += "#" + std::string(*id);
                landmarks.push_back(line);
            }
        }
        for (auto const& child : node.children)
            self(self, *child, nesting + 1);
    };
    visit(visit, *m_document, 0);
    text += "landmarks:";
    for (auto const& landmark : landmarks)
        text += " " + landmark;
    text += "\n";
    return text;
}

PageInspector::Answer PageInspector::count(std::string_view selector) const
{
    std::string error;
    auto list = parse_selector_list(selector, error);
    if (!list)
        return { {}, error };
    size_t matches = 0;
    auto visit = [&](auto&& self, Node const& node, int nesting) -> void {
        if (nesting > 200)
            return;
        if (node.is_element() && matches_any(node, *list))
            ++matches;
        for (auto const& child : node.children)
            self(self, *child, nesting + 1);
    };
    visit(visit, *m_document, 0);
    return { std::to_string(matches), {} };
}

PageInspector::Answer PageInspector::declared_style(std::string_view selector, std::string_view properties, std::vector<std::pair<std::string, std::string>> const& extra_sheets) const
{
    std::string error;
    auto list = parse_selector_list(selector, error);
    if (!list)
        return { {}, error };
    auto const* element = find_first_match(*m_document, *list);
    if (!element)
        return { {}, "Nothing on the page matches " + std::string(selector) + "." };
    if (is_password_field(*element))
        return { {}, "That is a password field. Password fields are off limits to AI." };

    std::vector<std::string> wanted;
    for (auto const& piece : split_top_level(properties, ',')) {
        auto name = lower(trim(piece));
        if (!name.empty())
            wanted.push_back(std::move(name));
    }
    auto keep = [&](std::string const& declaration) {
        return wanted.empty() || std::find(wanted.begin(), wanted.end(), declaration_name(declaration)) != wanted.end();
    };

    std::string css;
    collect_style_text(*m_document, css);
    std::vector<DeclaredRule> rules;
    collect_rules(without_comments(css), {}, *element, rules);
    if (auto inline_style = element->attribute("style"); inline_style && !inline_style->empty())
        rules.push_back({ {}, "style attribute", trim(*inline_style) });
    for (auto const& [name, sheet] : extra_sheets)
        collect_rules(without_comments(sheet), name, *element, rules);

    std::string text = describe(*element) + "\n";
    size_t shown = 0;
    for (auto const& rule : rules) {
        std::string lines;
        for (auto const& declaration : split_declarations(rule.body)) {
            if (keep(declaration))
                lines += "  " + declaration + ";\n";
        }
        if (lines.empty())
            continue;
        ++shown;
        text += (rule.context.empty() ? "" : rule.context + ": ") + rule.selector + " {\n" + lines + "}\n";
        if (text.size() > DECLARED_STYLE_LIMIT) {
            text = shorten(std::move(text), DECLARED_STYLE_LIMIT) + "\n(cut off; name the properties you need)\n";
            break;
        }
    }
    if (!shown)
        text += "No rule in the page's own style elements or style attribute sets this" + std::string(wanted.empty() ? "" : " property") + ".\n";
    text += "These are the rules the page itself declares, in order, then those of the person's themes (which win), with the later and more specific ones winning. Style sheets in other files, the browser's defaults, inherited values and :hover-style rules are not shown; use screenshot to see the result.\n";
    return { text, {} };
}

}
