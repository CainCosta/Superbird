/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Superbird/SiteCustomization.h>

#include <algorithm>
#include <cctype>
#include <map>
#include <optional>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace Web::Superbird::SiteCustomization {

// <cctype>'s classes for ASCII only. Under a UTF-8 locale macOS takes bytes 0x80 and up for Latin-1, so 0xA0 (inside
// "à") would count as a space.
static constexpr bool is_ascii_space_byte(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

static constexpr bool is_ascii_alnum_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

static constexpr char ascii_lower_byte(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c;
}

static std::string trim(std::string_view text)
{
    size_t begin = 0;
    size_t end = text.size();
    while (begin < end && is_ascii_space_byte(text[begin]))
        ++begin;
    while (end > begin && is_ascii_space_byte(text[end - 1]))
        --end;
    return std::string { text.substr(begin, end - begin) };
}

static std::string lower(std::string_view text)
{
    std::string result { text };
    std::transform(result.begin(), result.end(), result.begin(), [](char c) { return ascii_lower_byte(c); });
    return result;
}

static std::string unquote(std::string_view text)
{
    auto trimmed = trim(text);
    if (trimmed.size() >= 2 && (trimmed.front() == '"' || trimmed.front() == '\'') && trimmed.back() == trimmed.front())
        return trimmed.substr(1, trimmed.size() - 2);
    return trimmed;
}

struct SplitUrl {
    std::string scheme;
    std::string host;
    // The port the address names, or empty for the scheme's own.
    std::string port;
    // The path and the query, without the fragment.
    std::string path;
    std::string without_fragment;
};

static std::optional<SplitUrl> split_url(std::string_view url)
{
    auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos || scheme_end == 0)
        return {};
    SplitUrl result;
    result.scheme = lower(url.substr(0, scheme_end));
    auto fragment = url.find('#');
    auto without_fragment = url.substr(0, fragment);
    result.without_fragment = std::string { without_fragment };

    auto rest = without_fragment.substr(scheme_end + 3);
    auto authority_end = rest.find_first_of("/?");
    auto authority = rest.substr(0, authority_end);
    result.path = authority_end == std::string_view::npos ? "/" : std::string { rest.substr(authority_end) };
    if (result.path[0] == '?')
        result.path.insert(result.path.begin(), '/');

    if (auto at = authority.rfind('@'); at != std::string_view::npos)
        authority = authority.substr(at + 1);
    // An IPv6 address keeps its brackets and its colons.
    auto bracket = authority.rfind(']');
    if (auto colon = authority.rfind(':'); colon != std::string_view::npos && (bracket == std::string_view::npos || colon > bracket)) {
        result.port = std::string { authority.substr(colon + 1) };
        authority = authority.substr(0, colon);
    }
    result.host = lower(authority);
    // NB: A port that is the scheme's own is the same address as none.
    if ((result.scheme == "http" && result.port == "80") || (result.scheme == "https" && result.port == "443"))
        result.port.clear();
    return result;
}

enum class QuestionMark : uint8_t {
    // A '?' matches any one character, as in a Greasemonkey @include.
    Wildcard,
    // A '?' is a literal question mark, as in a Chrome match pattern's host and path.
    Literal,
};

// '*' matches any run of characters.
static bool wildcard_match(std::string_view pattern, std::string_view text, QuestionMark question_mark)
{
    size_t p = 0;
    size_t t = 0;
    size_t star = std::string_view::npos;
    size_t star_text = 0;
    while (t < text.size()) {
        // NB: A '*' in the pattern is always a wildcard, even facing a '*' in the address, so it can still backtrack.
        auto same = p < pattern.size() && pattern[p] != '*' && (pattern[p] == text[t] || (question_mark == QuestionMark::Wildcard && pattern[p] == '?'));
        if (same) {
            ++p;
            ++t;
        } else if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            star_text = t;
        } else if (star != std::string_view::npos) {
            p = star + 1;
            t = ++star_text;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*')
        ++p;
    return p == pattern.size();
}

static RegexMatcher s_regex_matcher = nullptr;

void set_regex_matcher(RegexMatcher matcher)
{
    s_regex_matcher = matcher;
}

enum class Anchoring : uint8_t {
    // Found anywhere in the address, as an @include or @exclude regular expression is in Greasemonkey and Tampermonkey.
    Anywhere,
    // The whole address, as a UserCSS regexp() asks.
    WholeAddress,
};

static bool regex_matches(std::string_view source, std::string_view flags, std::string_view text, Anchoring anchoring)
{
    if (!s_regex_matcher)
        return false;
    auto ignore_case = flags.find('i') != std::string_view::npos;
    if (anchoring == Anchoring::Anywhere)
        return s_regex_matcher(source, ignore_case, text);
    return s_regex_matcher("^(?:" + std::string { source } + ")$", ignore_case, text);
}

static bool match_pattern_matches(std::string_view pattern, SplitUrl const& url)
{
    if (pattern == "<all_urls>")
        return url.scheme == "http" || url.scheme == "https";

    auto scheme_end = pattern.find("://");
    if (scheme_end == std::string_view::npos)
        return false;
    auto scheme = pattern.substr(0, scheme_end);
    auto rest = pattern.substr(scheme_end + 3);
    auto path_start = rest.find('/');
    if (path_start == std::string_view::npos)
        return false;
    auto host = lower(rest.substr(0, path_start));
    auto path = rest.substr(path_start);
    // A host may name a port ("localhost:8080", or "*" for any); without one, any port matches, as in Tampermonkey.
    std::optional<std::string> port;
    auto bracket = host.rfind(']');
    if (auto colon = host.rfind(':'); colon != std::string::npos && (bracket == std::string::npos || colon > bracket)) {
        port = host.substr(colon + 1);
        host = host.substr(0, colon);
        if (*port != "*") {
            // A port is digits alone; anything else matches nothing.
            if (port->empty() || port->size() > 5 || port->find_first_not_of("0123456789") != std::string::npos)
                return false;
            port = std::to_string(std::strtoul(port->c_str(), nullptr, 10));
            // NB: Against the address's scheme, which the pattern's matched below, so "*://host:443/" names https's own.
            if ((url.scheme == "http" && *port == "80") || (url.scheme == "https" && *port == "443"))
                port = std::string {};
        }
    }
    if (port.has_value() && *port != "*" && *port != url.port)
        return false;

    if (scheme == "*") {
        if (url.scheme != "http" && url.scheme != "https")
            return false;
    } else if (lower(scheme) != url.scheme) {
        return false;
    }

    if (host != "*") {
        if (host.starts_with("*.")) {
            auto suffix = host.substr(2);
            if (url.host != suffix && !url.host.ends_with("." + suffix))
                return false;
        } else if (host != url.host) {
            return false;
        }
    }
    return wildcard_match(path, url.path, QuestionMark::Literal);
}

bool matches(UrlPattern const& pattern, std::string_view url)
{
    auto parts = split_url(url);
    if (!parts.has_value())
        return false;
    auto const& value = pattern.value;
    switch (pattern.kind) {
    case PatternKind::All:
        return true;
    case PatternKind::Match:
        return match_pattern_matches(value, *parts);
    case PatternKind::Glob:
        return wildcard_match(lower(value), lower(parts->without_fragment), QuestionMark::Wildcard);
    case PatternKind::Regex: {
        auto last_slash = value.rfind('/');
        if (value.size() < 2 || value[0] != '/' || last_slash == 0)
            return false;
        return regex_matches(value.substr(1, last_slash - 1), std::string_view { value }.substr(last_slash + 1), parts->without_fragment, Anchoring::Anywhere);
    }
    case PatternKind::Url:
        return parts->without_fragment == value || std::string { url } == value;
    case PatternKind::UrlPrefix:
        return parts->without_fragment.starts_with(value);
    case PatternKind::Domain: {
        auto domain = lower(value);
        return parts->host == domain || parts->host.ends_with("." + domain);
    }
    case PatternKind::RegexpAnchored:
        return regex_matches(value, "", parts->without_fragment, Anchoring::WholeAddress);
    }
    return false;
}

bool applies(std::vector<UrlPattern> const& includes, std::vector<UrlPattern> const& excludes, std::string_view url)
{
    auto parts = split_url(url);
    if (!parts.has_value() || (parts->scheme != "http" && parts->scheme != "https"))
        return false;
    for (auto const& exclude : excludes) {
        if (matches(exclude, url))
            return false;
    }
    for (auto const& include : includes) {
        if (matches(include, url))
            return true;
    }
    return false;
}

static UrlPattern include_pattern(std::string_view value)
{
    auto text = trim(value);
    if (text == "*")
        return { PatternKind::All, {} };
    if (text.size() > 2 && text[0] == '/' && text.rfind('/') > 0)
        return { PatternKind::Regex, text };
    return { PatternKind::Glob, text };
}

// Splits "key rest of the line" at the first run of whitespace.
static void split_key_value(std::string_view line, std::string& key, std::string& value)
{
    auto end = line.find_first_of(" \t");
    key = std::string { line.substr(0, end) };
    value = end == std::string_view::npos ? std::string {} : trim(line.substr(end));
}

static std::vector<std::string_view> split_lines(std::string_view text)
{
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (start <= text.size()) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos)
            end = text.size();
        auto line = text.substr(start, end - start);
        if (!line.empty() && line.back() == '\r')
            line.remove_suffix(1);
        lines.push_back(line);
        start = end + 1;
    }
    return lines;
}

std::vector<UrlPattern> site_patterns(Parsed const& parsed)
{
    if (parsed.kind == Kind::Script)
        return parsed.includes;
    std::vector<UrlPattern> patterns;
    for (auto const& section : parsed.sections)
        patterns.insert(patterns.end(), section.patterns.begin(), section.patterns.end());
    return patterns;
}

bool applies(Parsed const& parsed, std::string_view url)
{
    if (parsed.kind == Kind::Script)
        return applies(parsed.includes, parsed.excludes, url);
    return std::any_of(parsed.sections.begin(), parsed.sections.end(), [&](auto const& section) { return applies(section.patterns, {}, url); });
}

std::optional<Kind> kind_of_source(std::string_view source)
{
    if (source.find("==UserScript==") != std::string_view::npos)
        return Kind::Script;
    if (source.find("==UserStyle==") != std::string_view::npos)
        return Kind::Theme;
    return {};
}

Parsed parse_user_script(std::string_view source)
{
    Parsed parsed;
    parsed.kind = Kind::Script;

    auto lines = split_lines(source);
    size_t index = 0;
    while (index < lines.size() && lines[index].find("==UserScript==") == std::string_view::npos)
        ++index;
    if (index == lines.size()) {
        parsed.error = "It has no ==UserScript== header, so Superbird cannot tell what it is or where it runs.";
        return parsed;
    }

    bool closed = false;
    for (++index; index < lines.size(); ++index) {
        auto line = trim(lines[index]);
        if (line.find("==/UserScript==") != std::string::npos) {
            closed = true;
            ++index;
            break;
        }
        if (!line.starts_with("//"))
            continue;
        line = trim(std::string_view { line }.substr(2));
        if (line.empty() || line[0] != '@')
            continue;
        std::string key;
        std::string value;
        split_key_value(std::string_view { line }.substr(1), key, value);
        key = lower(key);

        if (key == "name") {
            if (parsed.name.empty())
                parsed.name = value;
        } else if (key == "namespace")
            parsed.name_space = value;
        else if (key == "version")
            parsed.version = value;
        else if (key == "description") {
            if (parsed.description.empty())
                parsed.description = value;
        } else if (key == "author")
            parsed.author = value;
        else if (key == "match")
            parsed.includes.push_back({ PatternKind::Match, value });
        else if (key == "include")
            parsed.includes.push_back(include_pattern(value));
        else if (key == "exclude")
            parsed.excludes.push_back(include_pattern(value));
        else if (key == "exclude-match")
            parsed.excludes.push_back({ PatternKind::Match, value });
        else if (key == "noframes")
            parsed.no_frames = true;
        else if (key == "require")
            parsed.requires_.push_back(value);
        else if (key == "run-at") {
            auto when = lower(value);
            if (when == "document-start")
                parsed.run_at = RunAt::Start;
            else if (when == "document-body" || when == "document-end")
                parsed.run_at = RunAt::Ready;
            else if (when == "document-idle")
                parsed.run_at = RunAt::Idle;
            else if (parsed.error.empty())
                parsed.error = "It asks to run at \"" + value + "\", which Superbird does not support. It runs at document-start, document-end or document-idle.";
        } else if (key == "grant") {
            bool allowed = value == "none" || value == "GM_addStyle" || value == "GM_info" || value == "unsafeWindow";
            if (!allowed && parsed.error.empty())
                parsed.error = "It needs " + value + ", which Superbird scripts do not get. Scripts here run as part of the page and can use only GM_addStyle and GM_info.";
        } else if (key == "resource") {
            if (parsed.error.empty())
                parsed.error = "It uses @resource, which Superbird scripts do not get.";
        }
    }

    if (!closed && parsed.error.empty())
        parsed.error = "Its ==UserScript== header is never closed with ==/UserScript==.";
    if (parsed.error.empty() && parsed.name.empty())
        parsed.error = "It has no @name.";
    if (parsed.error.empty() && parsed.includes.empty())
        parsed.error = "It has no @match or @include, so Superbird cannot tell which sites it runs on.";

    std::string body;
    for (; index < lines.size(); ++index) {
        body += lines[index];
        body += '\n';
    }
    parsed.script_body = body;
    return parsed;
}

namespace {

struct Variable {
    std::string name;
    std::string value;
};

// Splits a line on whitespace, keeping a quoted piece (with its quotes) together.
std::vector<std::string> tokenize(std::string_view line)
{
    std::vector<std::string> tokens;
    size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && is_ascii_space_byte(line[i]))
            ++i;
        if (i >= line.size())
            break;
        std::string token;
        if (line[i] == '"' || line[i] == '\'') {
            char quote = line[i];
            token += line[i++];
            while (i < line.size() && line[i] != quote) {
                if (line[i] == '\\' && i + 1 < line.size())
                    token += line[i++];
                token += line[i++];
            }
            if (i < line.size())
                token += line[i++];
        } else if (line[i] == '[') {
            while (i < line.size() && line[i] != ']')
                token += line[i++];
            if (i < line.size())
                token += line[i++];
        } else {
            while (i < line.size() && !is_ascii_space_byte(line[i]))
                token += line[i++];
        }
        tokens.push_back(std::move(token));
    }
    return tokens;
}

// Reads "@var type name "Label" default" into the value a style gets when the person changes nothing.
bool read_variable(std::string_view line, Variable& variable, std::string& error)
{
    auto tokens = tokenize(line);
    if (tokens.size() < 4) {
        error = "A @var line in its header is missing a part.";
        return false;
    }
    auto type = lower(tokens[0]);
    variable.name = tokens[1];
    auto const& fallback = tokens[3];
    if (type == "text" || type == "color") {
        variable.value = unquote(fallback);
    } else if (type == "checkbox") {
        variable.value = unquote(fallback) == "0" ? "0" : "1";
    } else if (type == "number" || type == "range") {
        if (fallback.size() >= 2 && fallback.front() == '[') {
            std::vector<std::string> parts;
            std::string current;
            bool in_quotes = false;
            for (size_t i = 1; i + 1 < fallback.size(); ++i) {
                char c = fallback[i];
                if (c == '"')
                    in_quotes = !in_quotes;
                else if (c == ',' && !in_quotes) {
                    parts.push_back(trim(current));
                    current.clear();
                } else
                    current += c;
            }
            parts.push_back(trim(current));
            variable.value = parts[0];
            if (parts.size() >= 5)
                variable.value += unquote(parts[4]);
        } else {
            variable.value = unquote(fallback);
        }
    } else {
        error = "It has a \"" + type + "\" option, which Superbird does not support yet.";
        return false;
    }
    return true;
}

bool skip_string_or_comment(std::string_view text, size_t& i)
{
    if (text[i] == '"' || text[i] == '\'') {
        char quote = text[i++];
        while (i < text.size() && text[i] != quote) {
            if (text[i] == '\\')
                ++i;
            ++i;
        }
        if (i < text.size())
            ++i;
        return true;
    }
    if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
        auto end = text.find("*/", i + 2);
        i = end == std::string_view::npos ? text.size() : end + 2;
        return true;
    }
    return false;
}

// Reads "url(...)", "domain(...)" and the others of an @-moz-document, separated by commas.
bool read_document_conditions(std::string_view prelude, std::vector<UrlPattern>& patterns)
{
    size_t i = 0;
    while (i < prelude.size()) {
        while (i < prelude.size() && (is_ascii_space_byte(prelude[i]) || prelude[i] == ','))
            ++i;
        if (i >= prelude.size())
            break;
        auto open = prelude.find('(', i);
        if (open == std::string_view::npos)
            return false;
        auto function = lower(trim(prelude.substr(i, open - i)));
        size_t j = open + 1;
        size_t argument_start = j;
        while (j < prelude.size() && prelude[j] != ')') {
            if (prelude[j] == '"' || prelude[j] == '\'') {
                skip_string_or_comment(prelude, j);
                continue;
            }
            ++j;
        }
        if (j >= prelude.size())
            return false;
        auto raw_argument = trim(prelude.substr(argument_start, j - argument_start));
        bool quoted = !raw_argument.empty() && (raw_argument[0] == '"' || raw_argument[0] == '\'');
        auto argument = unquote(raw_argument);
        if (quoted) {
            // A CSS string writes a backslash, and a quote of its own kind, with a backslash before them.
            std::string unescaped;
            for (size_t k = 0; k < argument.size(); ++k) {
                if (argument[k] == '\\' && k + 1 < argument.size() && (argument[k + 1] == '\\' || argument[k + 1] == '"' || argument[k + 1] == '\''))
                    ++k;
                unescaped += argument[k];
            }
            argument = std::move(unescaped);
        }
        i = j + 1;
        if (function == "url")
            patterns.push_back({ PatternKind::Url, argument });
        else if (function == "url-prefix")
            patterns.push_back({ PatternKind::UrlPrefix, argument });
        else if (function == "domain")
            patterns.push_back({ PatternKind::Domain, argument });
        else if (function == "regexp")
            patterns.push_back({ PatternKind::RegexpAnchored, argument });
        else
            return false;
    }
    return !patterns.empty();
}

bool only_comments_and_space(std::string_view text)
{
    size_t i = 0;
    while (i < text.size()) {
        if (is_ascii_space_byte(text[i])) {
            ++i;
        } else if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '*') {
            skip_string_or_comment(text, i);
        } else {
            return false;
        }
    }
    return true;
}

}

Parsed parse_user_css(std::string_view source)
{
    Parsed parsed;
    parsed.kind = Kind::Theme;

    auto open = source.find("==UserStyle==");
    auto close = source.find("==/UserStyle==");
    if (open == std::string_view::npos || close == std::string_view::npos || close < open) {
        parsed.error = "It has no ==UserStyle== header, so Superbird cannot tell what it is or where it applies.";
        return parsed;
    }

    std::string preprocessor = "default";
    std::vector<Variable> variables;
    for (auto raw_line : split_lines(source.substr(open + 13, close - open - 13))) {
        auto line = trim(raw_line);
        if (!line.empty() && line[0] == '*')
            line = trim(std::string_view { line }.substr(1));
        if (line.empty() || line[0] != '@')
            continue;
        std::string key;
        std::string value;
        split_key_value(std::string_view { line }.substr(1), key, value);
        key = lower(key);
        if (key == "name")
            parsed.name = value;
        else if (key == "namespace")
            parsed.name_space = value;
        else if (key == "version")
            parsed.version = value;
        else if (key == "description")
            parsed.description = value;
        else if (key == "author")
            parsed.author = value;
        else if (key == "preprocessor")
            preprocessor = lower(value);
        else if (key == "var" || key == "advanced") {
            Variable variable;
            std::string error;
            if (!read_variable(value, variable, error)) {
                if (parsed.error.empty())
                    parsed.error = error;
            } else {
                variables.push_back(std::move(variable));
            }
        }
    }

    if (parsed.error.empty() && preprocessor != "default")
        parsed.error = "It is written for the \"" + preprocessor + "\" preprocessor, which Superbird does not run. Plain CSS styles install as they are.";
    if (parsed.error.empty() && parsed.name.empty())
        parsed.error = "It has no @name.";
    if (!parsed.error.empty())
        return parsed;

    auto body_start = source.find("*/", close);
    std::string body = body_start == std::string_view::npos ? std::string {} : std::string { source.substr(body_start + 2) };

    for (auto const& variable : variables) {
        auto placeholder = "/*[[" + variable.name + "]]*/";
        size_t at = 0;
        while ((at = body.find(placeholder, at)) != std::string::npos) {
            body.replace(at, placeholder.size(), variable.value);
            at += variable.value.size();
        }
    }

    constexpr std::string_view document_rule = "@-moz-document";
    std::string global;
    size_t i = 0;
    int depth = 0;
    while (i < body.size()) {
        if (depth == 0 && body.compare(i, document_rule.size(), document_rule) == 0) {
            size_t j = i + document_rule.size();
            size_t prelude_end = j;
            while (prelude_end < body.size() && body[prelude_end] != '{') {
                if (!skip_string_or_comment(body, prelude_end))
                    ++prelude_end;
            }
            if (prelude_end >= body.size()) {
                parsed.error = "An @-moz-document in it never opens its block.";
                return parsed;
            }
            ThemeSection section;
            if (!read_document_conditions(std::string_view { body }.substr(j, prelude_end - j), section.patterns)) {
                parsed.error = "An @-moz-document in it has a condition Superbird cannot read. It can use url(), url-prefix(), domain() and regexp().";
                return parsed;
            }
            size_t k = prelude_end + 1;
            int inner_depth = 1;
            size_t inner_start = k;
            while (k < body.size() && inner_depth > 0) {
                if (skip_string_or_comment(body, k))
                    continue;
                if (body[k] == '{')
                    ++inner_depth;
                else if (body[k] == '}')
                    --inner_depth;
                ++k;
            }
            if (inner_depth != 0) {
                parsed.error = "An @-moz-document in it is never closed.";
                return parsed;
            }
            section.css = body.substr(inner_start, k - 1 - inner_start);
            parsed.sections.push_back(std::move(section));
            i = k;
            continue;
        }
        size_t before = i;
        if (skip_string_or_comment(body, i)) {
            global.append(body, before, i - before);
            continue;
        }
        if (body[i] == '{')
            ++depth;
        else if (body[i] == '}')
            depth = std::max(0, depth - 1);
        global += body[i++];
    }

    if (!only_comments_and_space(global))
        parsed.sections.insert(parsed.sections.begin(), ThemeSection { { { PatternKind::All, {} } }, global });
    return parsed;
}

namespace {

constexpr std::string_view CONDITIONAL_AT_RULES[] = { "media", "supports", "layer", "container", "scope", "document", "-moz-document", "starting-style" };
constexpr std::string_view DESCRIPTOR_AT_RULES[] = { "keyframes", "-webkit-keyframes", "-moz-keyframes", "font-face", "page", "property", "counter-style", "font-feature-values", "font-palette-values", "view-transition", "position-try" };

std::string at_rule_name(std::string_view prelude)
{
    auto text = trim(prelude);
    if (text.empty() || text[0] != '@')
        return {};
    size_t end = 1;
    while (end < text.size() && (is_ascii_alnum_byte(text[end]) || text[end] == '-'))
        ++end;
    return lower(text.substr(1, end - 1));
}

class ImportantWriter {
public:
    explicit ImportantWriter(std::string_view css)
        : m_css(css)
    {
    }

    std::string run()
    {
        rule_list(false);
        return std::move(m_out);
    }

private:
    // Reads up to the next ';', '{' or '}' outside strings, comments and parentheses, and returns what came before
    // it. Leaves m_i on that character.
    std::string statement()
    {
        size_t start = m_i;
        int parens = 0;
        while (m_i < m_css.size()) {
            if (skip_string_or_comment(m_css, m_i))
                continue;
            char c = m_css[m_i];
            if (c == '(')
                ++parens;
            else if (c == ')')
                parens = std::max(0, parens - 1);
            else if (parens == 0 && (c == ';' || c == '{' || c == '}'))
                break;
            ++m_i;
        }
        return std::string { m_css.substr(start, m_i - start) };
    }

    void copy_block_raw()
    {
        int depth = 1;
        while (m_i < m_css.size() && depth > 0) {
            size_t before = m_i;
            if (skip_string_or_comment(m_css, m_i)) {
                m_out.append(m_css.substr(before, m_i - before));
                continue;
            }
            if (m_css[m_i] == '{')
                ++depth;
            else if (m_css[m_i] == '}')
                --depth;
            m_out += m_css[m_i++];
        }
    }

    void rule_list(bool inside_block)
    {
        while (m_i < m_css.size()) {
            auto prelude = statement();
            if (m_i >= m_css.size()) {
                m_out += prelude;
                return;
            }
            char terminator = m_css[m_i++];
            if (terminator == ';') {
                m_out += prelude + ";";
            } else if (terminator == '}') {
                m_out += prelude + "}";
                if (inside_block)
                    return;
            } else {
                m_out += prelude + "{";
                open_block(prelude);
            }
        }
    }

    void open_block(std::string_view prelude)
    {
        auto name = at_rule_name(prelude);
        if (name.empty()) {
            declaration_block();
        } else if (std::find(std::begin(CONDITIONAL_AT_RULES), std::end(CONDITIONAL_AT_RULES), name) != std::end(CONDITIONAL_AT_RULES)) {
            rule_list(true);
        } else if (std::find(std::begin(DESCRIPTOR_AT_RULES), std::end(DESCRIPTOR_AT_RULES), name) != std::end(DESCRIPTOR_AT_RULES)) {
            copy_block_raw();
        } else {
            declaration_block();
        }
    }

    void emit_declaration(std::string const& declaration)
    {
        auto text = trim(declaration);
        if (text.empty()) {
            m_out += declaration;
            return;
        }
        auto lowered = lower(text);
        // NB: CSS allows space between the '!' and "important", as in "red ! important".
        auto is_important = lowered.ends_with("important") && trim(std::string_view { lowered }.substr(0, lowered.size() - 9)).ends_with('!');
        if (text.find(':') == std::string::npos || is_important) {
            m_out += declaration;
            return;
        }
        auto leading = declaration.substr(0, declaration.find_first_not_of(" \t\r\n"));
        m_out += leading + text + " !important";
    }

    void declaration_block()
    {
        while (m_i < m_css.size()) {
            auto text = statement();
            if (m_i >= m_css.size()) {
                m_out += text;
                return;
            }
            char terminator = m_css[m_i++];
            if (terminator == ';') {
                emit_declaration(text);
                m_out += ';';
            } else if (terminator == '}') {
                emit_declaration(text);
                m_out += '}';
                return;
            } else {
                // A rule nested in a rule.
                m_out += text + "{";
                open_block(text);
            }
        }
    }

    std::string_view m_css;
    size_t m_i { 0 };
    std::string m_out;
};

}

std::string force_important(std::string_view css)
{
    return ImportantWriter { css }.run();
}

std::string json_escape(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 8);
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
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
        default:
            if (c < 0x20) {
                char buffer[8];
                std::snprintf(buffer, sizeof(buffer), "\\u%04x", c);
                out += buffer;
            } else if (c == 0xE2 && i + 2 < text.size() && static_cast<unsigned char>(text[i + 1]) == 0x80 && (static_cast<unsigned char>(text[i + 2]) == 0xA8 || static_cast<unsigned char>(text[i + 2]) == 0xA9)) {
                // U+2028 and U+2029 end a line in JavaScript, though not in JSON.
                out += static_cast<unsigned char>(text[i + 2]) == 0xA8 ? "\\u2028" : "\\u2029";
                i += 2;
            } else {
                out += static_cast<char>(c);
            }
        }
    }
    return out;
}

// GM_addStyle waits for somewhere to put the style when the page has not made one yet.
static constexpr std::string_view SCRIPT_PRELUDE = R"JS(
var unsafeWindow = window;
function GM_addStyle(css) {
    var style = document.createElement("style");
    style.textContent = css;
    var add = function () { (document.head || document.documentElement).appendChild(style); };
    if (document.head || document.documentElement) add();
    else document.addEventListener("DOMContentLoaded", add, { once: true });
    return style;
}
)JS";

std::string compose_script(Parsed const& parsed, std::vector<std::string> const& required_sources)
{
    std::string info = "{\"scriptHandler\":\"Superbird\",\"version\":\"1\",\"script\":{\"name\":\"" + json_escape(parsed.name)
        + "\",\"namespace\":\"" + json_escape(parsed.name_space) + "\",\"version\":\"" + json_escape(parsed.version)
        + "\",\"description\":\"" + json_escape(parsed.description) + "\"}}";

    std::string code = "(function () {\n";
    code += "var GM_info = " + info + ";\n";
    code += SCRIPT_PRELUDE;
    code += "var run = function () { try {\n";
    for (auto const& required : required_sources)
        code += required + "\n;\n";
    code += parsed.script_body;
    code += "\n} catch (error) { console.error(\"Superbird user script \" + GM_info.script.name + \" failed:\", error); } };\n";
    switch (parsed.run_at) {
    case RunAt::Start:
        code += "run();\n";
        break;
    case RunAt::Ready:
        code += "if (document.readyState === \"loading\") document.addEventListener(\"DOMContentLoaded\", run, { once: true }); else run();\n";
        break;
    case RunAt::Idle:
        code += "var later = function () { setTimeout(run, 0); };\n";
        code += "if (document.readyState === \"complete\") later(); else window.addEventListener(\"load\", later, { once: true });\n";
        break;
    }
    code += "})();\n";
    return code;
}

static char const* pattern_kind_name(PatternKind kind)
{
    switch (kind) {
    case PatternKind::All:
        return "all";
    case PatternKind::Match:
        return "match";
    case PatternKind::Glob:
        return "glob";
    case PatternKind::Regex:
        return "regex";
    case PatternKind::Url:
        return "url";
    case PatternKind::UrlPrefix:
        return "prefix";
    case PatternKind::Domain:
        return "domain";
    case PatternKind::RegexpAnchored:
        return "regexp";
    }
    return "all";
}

static void write_patterns(std::string& out, std::vector<UrlPattern> const& patterns)
{
    out += '[';
    for (size_t i = 0; i < patterns.size(); ++i) {
        if (i)
            out += ',';
        out += std::string { "{\"kind\":\"" } + pattern_kind_name(patterns[i].kind) + "\",\"value\":\"" + json_escape(patterns[i].value) + "\"}";
    }
    out += ']';
}

std::string entries_to_json(std::vector<Entry> const& entries)
{
    std::string out = "[";
    for (size_t i = 0; i < entries.size(); ++i) {
        auto const& entry = entries[i];
        if (i)
            out += ',';
        out += "{\"id\":" + std::to_string(entry.id) + ",\"kind\":\"" + (entry.kind == Kind::Theme ? "theme" : "script") + "\",\"noFrames\":" + (entry.no_frames ? "true" : "false") + ",\"include\":";
        write_patterns(out, entry.includes);
        out += ",\"exclude\":";
        write_patterns(out, entry.excludes);
        out += ",\"content\":\"" + json_escape(entry.content) + "\"}";
    }
    out += ']';
    return out;
}

namespace {

// Object members are a named struct, not std::pair<std::string, JsonValue>: with clang and libstdc++ (the Linux build)
// the pair's traits need JsonValue's destructor, which needs the pair again, so it fails on an incomplete type. libc++
// and g++ accept it. find() is defined after JsonMember because it needs JsonMember complete.
struct JsonMember;

struct JsonValue {
    enum class Type { Null, Bool, Number, String, Array, Object } type { Type::Null };
    bool boolean { false };
    double number { 0 };
    std::string string;
    std::vector<JsonValue> array;
    std::vector<JsonMember> object;

    JsonValue const* find(std::string_view key) const;
};

struct JsonMember {
    std::string key;
    JsonValue value;
};

JsonValue const* JsonValue::find(std::string_view key) const
{
    for (auto const& member : object) {
        if (member.key == key)
            return &member.value;
    }
    return nullptr;
}

class JsonReader {
public:
    explicit JsonReader(std::string_view text)
        : m_text(text)
    {
    }

    std::optional<JsonValue> read()
    {
        JsonValue value;
        if (!value_at(value, 0))
            return {};
        skip_space();
        if (m_i != m_text.size())
            return {};
        return value;
    }

private:
    void skip_space()
    {
        while (m_i < m_text.size() && is_ascii_space_byte(m_text[m_i]))
            ++m_i;
    }

    bool literal(std::string_view word)
    {
        if (m_text.compare(m_i, word.size(), word) != 0)
            return false;
        m_i += word.size();
        return true;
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

    bool hex4(uint32_t& result)
    {
        if (m_i + 4 > m_text.size())
            return false;
        result = 0;
        for (int n = 0; n < 4; ++n) {
            char c = m_text[m_i++];
            result <<= 4;
            if (c >= '0' && c <= '9')
                result |= c - '0';
            else if (c >= 'a' && c <= 'f')
                result |= c - 'a' + 10;
            else if (c >= 'A' && c <= 'F')
                result |= c - 'A' + 10;
            else
                return false;
        }
        return true;
    }

    bool string_at(std::string& out)
    {
        if (m_i >= m_text.size() || m_text[m_i] != '"')
            return false;
        ++m_i;
        while (m_i < m_text.size() && m_text[m_i] != '"') {
            char c = m_text[m_i++];
            if (c != '\\') {
                out += c;
                continue;
            }
            if (m_i >= m_text.size())
                return false;
            char escape = m_text[m_i++];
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
                uint32_t code_point;
                if (!hex4(code_point))
                    return false;
                if (code_point >= 0xD800 && code_point < 0xDC00 && m_text.compare(m_i, 2, "\\u") == 0) {
                    m_i += 2;
                    uint32_t low;
                    if (!hex4(low) || low < 0xDC00 || low > 0xDFFF)
                        return false;
                    code_point = 0x10000 + ((code_point - 0xD800) << 10) + (low - 0xDC00);
                }
                append_utf8(out, code_point);
                break;
            }
            default:
                return false;
            }
        }
        if (m_i >= m_text.size())
            return false;
        ++m_i;
        return true;
    }

    bool value_at(JsonValue& value, int depth)
    {
        if (depth > 32)
            return false;
        skip_space();
        if (m_i >= m_text.size())
            return false;
        char c = m_text[m_i];
        if (c == '{') {
            ++m_i;
            value.type = JsonValue::Type::Object;
            skip_space();
            if (m_i < m_text.size() && m_text[m_i] == '}') {
                ++m_i;
                return true;
            }
            while (true) {
                skip_space();
                std::string key;
                if (!string_at(key))
                    return false;
                skip_space();
                if (m_i >= m_text.size() || m_text[m_i++] != ':')
                    return false;
                JsonValue member;
                if (!value_at(member, depth + 1))
                    return false;
                value.object.push_back({ std::move(key), std::move(member) });
                skip_space();
                if (m_i >= m_text.size())
                    return false;
                if (m_text[m_i] == ',') {
                    ++m_i;
                    continue;
                }
                if (m_text[m_i] == '}') {
                    ++m_i;
                    return true;
                }
                return false;
            }
        }
        if (c == '[') {
            ++m_i;
            value.type = JsonValue::Type::Array;
            skip_space();
            if (m_i < m_text.size() && m_text[m_i] == ']') {
                ++m_i;
                return true;
            }
            while (true) {
                JsonValue element;
                if (!value_at(element, depth + 1))
                    return false;
                value.array.push_back(std::move(element));
                skip_space();
                if (m_i >= m_text.size())
                    return false;
                if (m_text[m_i] == ',') {
                    ++m_i;
                    continue;
                }
                if (m_text[m_i] == ']') {
                    ++m_i;
                    return true;
                }
                return false;
            }
        }
        if (c == '"') {
            value.type = JsonValue::Type::String;
            return string_at(value.string);
        }
        if (literal("true")) {
            value.type = JsonValue::Type::Bool;
            value.boolean = true;
            return true;
        }
        if (literal("false")) {
            value.type = JsonValue::Type::Bool;
            return true;
        }
        if (literal("null"))
            return true;
        size_t start = m_i;
        while (m_i < m_text.size() && (std::isdigit(static_cast<unsigned char>(m_text[m_i])) || std::string_view { "+-.eE" }.find(m_text[m_i]) != std::string_view::npos))
            ++m_i;
        if (start == m_i)
            return false;
        value.type = JsonValue::Type::Number;
        value.number = std::strtod(std::string { m_text.substr(start, m_i - start) }.c_str(), nullptr);
        return true;
    }

    std::string_view m_text;
    size_t m_i { 0 };
};

std::optional<PatternKind> pattern_kind_from_name(std::string_view name)
{
    for (auto kind : { PatternKind::All, PatternKind::Match, PatternKind::Glob, PatternKind::Regex, PatternKind::Url, PatternKind::UrlPrefix, PatternKind::Domain, PatternKind::RegexpAnchored }) {
        if (name == pattern_kind_name(kind))
            return kind;
    }
    return {};
}

bool read_patterns(JsonValue const* value, std::vector<UrlPattern>& patterns)
{
    if (!value || value->type != JsonValue::Type::Array)
        return false;
    for (auto const& element : value->array) {
        auto const* kind = element.find("kind");
        auto const* text = element.find("value");
        if (!kind || !text || kind->type != JsonValue::Type::String || text->type != JsonValue::Type::String)
            return false;
        auto parsed_kind = pattern_kind_from_name(kind->string);
        if (!parsed_kind.has_value())
            return false;
        patterns.push_back({ *parsed_kind, text->string });
    }
    return true;
}

}

std::optional<std::vector<Entry>> entries_from_json(std::string_view json)
{
    auto root = JsonReader { json }.read();
    if (!root.has_value() || root->type != JsonValue::Type::Array)
        return {};
    std::vector<Entry> entries;
    for (auto const& element : root->array) {
        Entry entry;
        auto const* id = element.find("id");
        auto const* kind = element.find("kind");
        auto const* no_frames = element.find("noFrames");
        auto const* content = element.find("content");
        if (!id || !kind || !no_frames || !content || id->type != JsonValue::Type::Number || kind->type != JsonValue::Type::String
            || no_frames->type != JsonValue::Type::Bool || content->type != JsonValue::Type::String)
            return {};
        entry.id = static_cast<int64_t>(id->number);
        entry.kind = kind->string == "script" ? Kind::Script : Kind::Theme;
        entry.no_frames = no_frames->boolean;
        entry.content = content->string;
        if (!read_patterns(element.find("include"), entry.includes) || !read_patterns(element.find("exclude"), entry.excludes))
            return {};
        entries.push_back(std::move(entry));
    }
    return entries;
}

}
