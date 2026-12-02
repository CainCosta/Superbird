/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/AsciiCase.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>

namespace Superbird::Ai {

static bool starts_with_ignoring_case(std::string_view text, std::string_view prefix)
{
    if (text.size() < prefix.size())
        return false;
    for (size_t index = 0; index < prefix.size(); ++index) {
        char c = text[index];
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
        if (c != prefix[index])
            return false;
    }
    return true;
}

static bool is_exactly_about_page(std::string_view address, std::string_view page)
{
    if (!starts_with_ignoring_case(address, page))
        return false;
    auto rest = address.substr(page.size());
    return rest.empty() || rest[0] == '?' || rest[0] == '#';
}

bool is_address_available(std::string_view address)
{
    // NB: Only what an allow-list names is available, so a scheme spelled in a way a list does not expect is refused.
    if (starts_with_ignoring_case(address, "https://") || starts_with_ignoring_case(address, "http://"))
        return true;
    return is_exactly_about_page(address, "about:blank") || is_exactly_about_page(address, "about:newtab");
}

std::optional<std::string> normalize_address(std::string_view address)
{
    while (!address.empty() && (address.front() == ' ' || address.front() == '\t' || address.front() == '\n'))
        address.remove_prefix(1);
    while (!address.empty() && (address.back() == ' ' || address.back() == '\t' || address.back() == '\n'))
        address.remove_suffix(1);
    if (address.empty())
        return std::nullopt;

    // A scheme is a letter followed by letters, digits, "+", "-" or "." and then ":". "localhost:3000" has none an AI
    // meant: a colon followed by a port is a host.
    size_t colon = address.find(':');
    bool has_scheme = false;
    if (colon != std::string_view::npos && colon > 0) {
        has_scheme = true;
        for (size_t index = 0; index < colon; ++index) {
            char c = address[index];
            bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
            bool other = (c >= '0' && c <= '9') || c == '+' || c == '-' || c == '.';
            if (!(letter || (index > 0 && other))) {
                has_scheme = false;
                break;
            }
        }
        if (has_scheme && colon + 1 < address.size()) {
            size_t digits = 0;
            bool all_digits = true;
            for (size_t index = colon + 1; index < address.size() && address[index] != '/'; ++index, ++digits) {
                if (address[index] < '0' || address[index] > '9') {
                    all_digits = false;
                    break;
                }
            }
            if (all_digits && digits > 0)
                has_scheme = false;
        }
    }

    std::string result;
    if (has_scheme)
        result = std::string(address);
    else
        result = "https://" + std::string(address);
    if (!is_address_available(result))
        return std::nullopt;
    return result;
}

std::optional<std::string_view> why_tab_is_not_available(TabFacts const& tab)
{
    if (tab.is_private)
        return TAB_NOT_AVAILABLE;
    if (!is_address_available(tab.address))
        return TAB_NOT_AVAILABLE;
    return std::nullopt;
}

std::string describe_key_press(KeyPress const& press)
{
    std::string text;
    if (press.ctrl)
        text += "Ctrl+";
    if (press.alt)
        text += "Alt+";
    if (press.meta)
        text += "Meta+";
    if (press.shift)
        text += "Shift+";
    return text + press.key;
}

std::optional<KeyPress> parse_key_press(std::string_view text)
{
    static constexpr std::string_view NAMES[] = {
        "Enter", "Tab", "Escape", "Backspace", "Delete", "Space", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight",
        "Home", "End", "PageUp", "PageDown"
    };
    KeyPress press;
    // NB: Modifiers in any order and case, each once, joined to the key with +.
    for (;;) {
        auto plus = text.find('+');
        if (plus == std::string_view::npos || plus == 0 || plus + 1 >= text.size())
            break;
        auto lower = std::string(text.substr(0, plus));
        for (auto& c : lower) {
            if (c >= 'A' && c <= 'Z')
                c = static_cast<char>(c - 'A' + 'a');
        }
        bool* flag = nullptr;
        if (lower == "shift")
            flag = &press.shift;
        else if (lower == "ctrl" || lower == "control")
            flag = &press.ctrl;
        else if (lower == "alt" || lower == "option")
            flag = &press.alt;
        else if (lower == "meta" || lower == "cmd" || lower == "command" || lower == "super")
            flag = &press.meta;
        if (!flag || *flag)
            return std::nullopt;
        *flag = true;
        text.remove_prefix(plus + 1);
    }
    for (auto name : NAMES) {
        if (text == name) {
            press.key = std::string(name);
            return press;
        }
    }
    // A single printable ASCII character, which is also how "+" and "-" are named.
    if (text.size() == 1 && text[0] > ' ' && text[0] < 0x7f) {
        press.key = std::string(text);
        return press;
    }
    return std::nullopt;
}

static bool is_css_whitespace(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f';
}

std::optional<std::string> why_ai_theme_css_is_refused(std::string_view css)
{
    // What is outside comments and strings, where a function or an at-rule can be. NB: This reads comments, strings
    // and unquoted url()s the way CSS does (a "/*" or a quote inside url(data:…) is part of the address, and a string
    // ends at a line break), and refuses what CSS would read differently, so nothing can hide from the checks below.
    std::string code;
    for (size_t i = 0; i < css.size(); ++i) {
        char c = css[i];
        if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            auto end = css.find("*/", i + 2);
            if (end == std::string_view::npos)
                return std::string("A theme an AI makes cannot end inside a comment.");
            i = end + 1;
            code += ' ';
            continue;
        }
        if (c == '"' || c == '\'') {
            // A string stands in the code as "d" when it is a data: address and "x" otherwise.
            auto quote = c;
            auto start = i + 1;
            for (++i; i < css.size() && css[i] != quote; ++i) {
                if (css[i] == '\n' || css[i] == '\r' || css[i] == '\f')
                    return std::string("A theme an AI makes cannot break a line inside a string.");
                if (css[i] == '\\')
                    ++i;
            }
            if (i >= css.size())
                return std::string("A theme an AI makes cannot end inside a string.");
            auto content = ascii_lowercase(css.substr(start, i - start));
            auto first = content.find_first_not_of(" \t\n\r\f");
            auto is_data = first != std::string::npos && std::string_view(content).substr(first).starts_with("data:") && content.find('\\') == std::string::npos;
            code += is_data ? "\"d\"" : "\"x\"";
            continue;
        }
        if (c == '\\')
            return std::string("A theme an AI makes cannot use CSS escapes outside strings.");
        if ((c == 'u' || c == 'U') && starts_with_ignoring_case(css.substr(i), "url(")) {
            auto j = i + 4;
            while (j < css.size() && is_css_whitespace(css[j]))
                ++j;
            if (j < css.size() && (css[j] == '"' || css[j] == '\'')) {
                // A string follows, read as any other.
                code += "url(";
                i = j - 1;
                continue;
            }
            // An unquoted address runs to its ")", and may hold nothing CSS would read another way.
            auto start = j;
            for (; j < css.size() && css[j] != ')'; ++j) {
                auto byte = static_cast<unsigned char>(css[j]);
                if (is_css_whitespace(css[j])) {
                    while (j < css.size() && is_css_whitespace(css[j]))
                        ++j;
                    if (j < css.size() && css[j] != ')')
                        return std::string("A theme an AI makes can use url() only with a data: address, as it may load nothing from the network.");
                    break;
                }
                if (css[j] == '"' || css[j] == '\'' || css[j] == '(' || css[j] == '\\' || byte < 0x20 || byte == 0x7f)
                    return std::string("A theme an AI makes can use url() only with a data: address, as it may load nothing from the network.");
            }
            if (j >= css.size())
                return std::string("A theme an AI makes cannot end inside a url().");
            if (!starts_with_ignoring_case(css.substr(start), "data:"))
                return std::string("A theme an AI makes can use url() only with a data: address, as it may load nothing from the network.");
            code += "url(\"d\")";
            i = j;
            continue;
        }
        code += c;
    }
    code = ascii_lowercase(code);
    // NB: Spaces may sit between a function's name and its parenthesis in some parsers' eyes, so they are removed.
    std::string squeezed;
    for (char c : code) {
        if (c != ' ' && c != '\t' && c != '\n' && c != '\r' && c != '\f')
            squeezed += c;
    }
    for (std::string_view at_rule : { "@import", "@font-face", "@namespace" }) {
        if (squeezed.find(at_rule) != std::string::npos)
            return "A theme an AI makes cannot use " + std::string(at_rule) + ", as it loads from the network.";
    }
    for (std::string_view function : { "image-set(", "image(", "cross-fade(", "element(", "src(" }) {
        if (squeezed.find(function) != std::string::npos)
            return "A theme an AI makes cannot use " + std::string(function) + "), as it can load from the network.";
    }
    // Only data: addresses in url(), which load nothing.
    for (size_t at = squeezed.find("url("); at != std::string::npos; at = squeezed.find("url(", at + 4)) {
        auto inside = std::string_view(squeezed).substr(at + 4);
        if (!inside.starts_with("data:") && !inside.starts_with("\"d\""))
            return std::string("A theme an AI makes can use url() only with a data: address, as it may load nothing from the network.");
    }
    return std::nullopt;
}

static bool names_a_site(std::string_view host);
static constexpr size_t MAX_AI_THEME_REGEXP_LENGTH = 256;

// A regexp() pinned to one host: ^https://example\.com/ (or https? or http) then anything, with no | outside
// parentheses, which could start a second pattern for any site, and no backreferences or lookarounds, which an AI's
// pattern does not need and which can take a long time to match.
static std::optional<std::string> why_ai_theme_regexp_is_refused(std::string_view pattern)
{
    static std::string const pin = "A regexp() in a theme an AI makes must be pinned to one host: start it with ^https://example\\.com/ (dots escaped), and use no | outside parentheses.";
    if (pattern.size() > MAX_AI_THEME_REGEXP_LENGTH)
        return "A regexp() in a theme an AI makes is at most " + std::to_string(MAX_AI_THEME_REGEXP_LENGTH) + " characters.";
    std::string_view rest = pattern;
    for (std::string_view prefix : { "^https?://", "^https://", "^http://" }) {
        if (rest.starts_with(prefix)) {
            rest.remove_prefix(prefix.size());
            break;
        }
    }
    if (rest.size() == pattern.size())
        return pin;
    // The host: letters, digits and hyphens, with escaped dots between them, up to the slash.
    std::string host;
    size_t index = 0;
    for (; index < rest.size() && rest[index] != '/'; ++index) {
        char c = rest[index];
        if (c == '\\' && index + 1 < rest.size() && rest[index + 1] == '.') {
            host += '.';
            ++index;
            continue;
        }
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
            return pin;
        host += c;
    }
    if (index >= rest.size() || !names_a_site(host))
        return pin;
    // NB: The slash ends the host only if nothing after it can make it optional or repeat it.
    if (index + 1 < rest.size() && (rest[index + 1] == '?' || rest[index + 1] == '*' || rest[index + 1] == '+' || rest[index + 1] == '{'))
        return pin;
    int depth = 0;
    bool in_class = false;
    for (size_t i = index; i < rest.size(); ++i) {
        char c = rest[i];
        if (c == '\\') {
            if (!in_class && i + 1 < rest.size() && rest[i + 1] >= '1' && rest[i + 1] <= '9')
                return std::string("A regexp() in a theme an AI makes has no backreferences.");
            ++i;
            continue;
        }
        // NB: Inside [...] a ( ) or | is a character, not a group or an alternative.
        if (in_class) {
            if (c == ']')
                in_class = false;
            continue;
        }
        if (c == '[') {
            in_class = true;
            continue;
        }
        if (c == '(') {
            if (i + 2 < rest.size() && rest[i + 1] == '?' && (rest[i + 2] == '=' || rest[i + 2] == '!' || rest[i + 2] == '<'))
                return std::string("A regexp() in a theme an AI makes has no lookarounds.");
            ++depth;
        } else if (c == ')') {
            if (--depth < 0)
                return pin;
        } else if (c == '|' && depth <= 0) {
            return pin;
        }
    }
    if (in_class || depth != 0)
        return pin;
    return std::nullopt;
}

// Whether a host names one site: a name with a dot, or localhost.
static bool names_a_site(std::string_view host)
{
    while (host.ends_with("."))
        host.remove_suffix(1);
    // NB: "localhost" is one computer; another name without a dot ("com") may be a whole top-level domain.
    if (host == "localhost")
        return true;
    if (host.empty() || host.starts_with(".") || host.find('.') == std::string_view::npos)
        return false;
    for (char c : host) {
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || static_cast<unsigned char>(c) >= 0x80))
            return false;
    }
    return true;
}

std::optional<std::string> why_ai_theme_site_is_refused(AiThemeSite kind, std::string_view value)
{
    static std::string const every_site = "A theme an AI makes must name its sites, not apply to every site. Use @-moz-document domain(\"example.com\").";
    switch (kind) {
    case AiThemeSite::Domain:
        if (!names_a_site(value))
            return every_site;
        return std::nullopt;
    case AiThemeSite::Url:
    case AiThemeSite::UrlPrefix: {
        auto scheme_end = value.find("://");
        if (scheme_end == std::string_view::npos)
            return every_site;
        auto rest = value.substr(scheme_end + 3);
        auto host_end = rest.find_first_of("/:?#");
        // NB: A prefix that stops inside its host ("https://www.") would take every site that starts that way.
        if (host_end == std::string_view::npos && kind == AiThemeSite::UrlPrefix)
            return every_site;
        if (!names_a_site(rest.substr(0, host_end)))
            return every_site;
        return std::nullopt;
    }
    case AiThemeSite::Regexp:
        return why_ai_theme_regexp_is_refused(value);
    case AiThemeSite::Other:
        break;
    }
    return std::string("A theme an AI makes names its sites with domain(), url(), url-prefix() or a regexp() pinned to one host.");
}

// Whether a host is four decimal numbers from 0 to 255, written the one plain way (no leading zeros), that are a
// public address: not this computer, a local network, link-local, shared, multicast or reserved.
static bool is_plain_public_ipv4(std::string_view host)
{
    unsigned parts[4] {};
    size_t index = 0;
    size_t start = 0;
    for (size_t i = 0; i <= host.size(); ++i) {
        if (i < host.size() && host[i] != '.') {
            if (host[i] < '0' || host[i] > '9')
                return false;
            continue;
        }
        auto part = host.substr(start, i - start);
        if (index >= 4 || part.empty() || part.size() > 3 || (part.size() > 1 && part[0] == '0'))
            return false;
        unsigned value = 0;
        for (char c : part)
            value = value * 10 + static_cast<unsigned>(c - '0');
        if (value > 255)
            return false;
        parts[index++] = value;
        start = i + 1;
    }
    if (index != 4)
        return false;
    auto is_local = parts[0] == 0 || parts[0] == 10 || parts[0] == 127 || (parts[0] == 169 && parts[1] == 254) || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) || (parts[0] == 192 && parts[1] == 168) || (parts[0] == 100 && parts[1] >= 64 && parts[1] <= 127) || (parts[0] == 198 && (parts[1] == 18 || parts[1] == 19)) || (parts[0] == 192 && parts[1] == 0 && parts[2] == 0);
    return !is_local && parts[0] < 224;
}

bool is_public_web_address(std::string_view address)
{
    auto text = ascii_lowercase(address);
    if (!text.starts_with("https://"))
        return false;
    // NB: A backslash, a space or a control character is read differently by different URL parsers.
    for (char c : text) {
        if (c == '\\' || static_cast<unsigned char>(c) <= ' ' || c == 0x7f)
            return false;
    }
    auto rest = std::string_view(text).substr(8);
    auto end = rest.find_first_of("/?#");
    auto authority = rest.substr(0, end);
    if (auto at = authority.rfind('@'); at != std::string_view::npos)
        authority = authority.substr(at + 1);
    std::string_view host = authority;
    if (host.starts_with("[")) {
        // Any IPv6 literal: the public ones are no use for a library, and the rest are local.
        return false;
    }
    if (auto colon = host.rfind(':'); colon != std::string_view::npos)
        host = host.substr(0, colon);
    while (host.ends_with("."))
        host.remove_suffix(1);
    if (host.empty() || host == "localhost" || host.ends_with(".localhost") || host.ends_with(".local") || host.ends_with(".internal") || host.find('.') == std::string_view::npos)
        return false;
    // NB: Only letters, digits, dots and hyphens, so a host cannot be percent-encoded or spelled some other way that a
    //     URL parser would read as a different one.
    for (char c : host) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return false;
    }
    // A host whose last part is a number is an IP address however it is written ("127.1", "0x7f.1", "010.0.0.1"), and
    // only the plain four-number form of a public one is taken.
    auto last = host.substr(host.rfind('.') + 1);
    auto last_is_number = !last.empty() && (last.find_first_not_of("0123456789") == std::string_view::npos || last.starts_with("0x"));
    if (last_is_number)
        return is_plain_public_ipv4(host);
    return true;
}

std::optional<std::string> why_ai_script_site_is_refused(AiScriptSite kind, std::string_view value, std::function<bool(std::string_view host)> const& is_public_suffix)
{
    static std::string const every_site = "A script an AI saves or switches on must name its sites, not run on every site. Use @match https://example.com/* (or *://*.example.com/*).";
    // NB: An @include is matched as a wildcard over the whole address, so a * or ? in it can reach past its host
    //     ("http*://example.com/*" runs on https://evil.com/?r=http://example.com/); only @match keeps to its host.
    if (kind != AiScriptSite::Match)
        return std::string("A script an AI saves or switches on names its sites with @match patterns, such as @match https://example.com/*, not @include or regular expressions.");
    auto scheme_end = value.find("://");
    if (scheme_end == std::string_view::npos)
        return every_site;
    auto rest = value.substr(scheme_end + 3);
    auto path_start = rest.find('/');
    if (path_start == std::string_view::npos)
        return every_site;
    auto host = rest.substr(0, path_start);
    if (auto colon = host.rfind(':'); colon != std::string_view::npos)
        host = host.substr(0, colon);
    // NB: A leading "*." takes the site's subdomains, which are still that one site, unless what follows is a suffix
    //     anyone can register under ("*.co.uk", "*.github.io"). A * anywhere else in the host matches nothing.
    bool takes_subdomains = host.starts_with("*.");
    if (takes_subdomains)
        host.remove_prefix(2);
    if (!names_a_site(host))
        return every_site;
    if (takes_subdomains) {
        // NB: No top-level domain is all digits, so "*.0.1" is a piece of an IP address, which the suffix list does
        //     not know and the matcher would take for every address ending in it (127.0.0.1, 192.168.0.1).
        auto trimmed = host;
        while (trimmed.ends_with("."))
            trimmed.remove_suffix(1);
        auto last_label = trimmed.substr(trimmed.rfind('.') + 1);
        if (last_label.find_first_not_of("0123456789") == std::string_view::npos)
            return every_site;
        if (!is_public_suffix || is_public_suffix(host))
            return every_site;
    }
    return std::nullopt;
}

}
