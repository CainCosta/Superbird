/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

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

std::optional<KeyPress> parse_key_press(std::string_view text)
{
    static constexpr std::string_view NAMES[] = {
        "Enter", "Tab", "Escape", "Backspace", "Delete", "Space", "ArrowUp", "ArrowDown", "ArrowLeft", "ArrowRight",
        "Home", "End", "PageUp", "PageDown"
    };
    KeyPress press;
    constexpr std::string_view shift = "Shift+";
    if (text.size() > shift.size() && text.substr(0, shift.size()) == shift) {
        press.shift = true;
        text.remove_prefix(shift.size());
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

static std::string lowercase_ascii(std::string_view text)
{
    std::string out(text);
    for (auto& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::optional<std::string> why_ai_theme_css_is_refused(std::string_view css)
{
    // What is outside comments and strings, where a function or an at-rule can be.
    std::string code;
    for (size_t i = 0; i < css.size(); ++i) {
        char c = css[i];
        if (c == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            auto end = css.find("*/", i + 2);
            if (end == std::string_view::npos)
                break;
            i = end + 1;
            code += ' ';
            continue;
        }
        if (c == '"' || c == '\'') {
            // A string stands in the code as "d" when it is a data: address and "x" otherwise.
            auto quote = c;
            auto start = i + 1;
            for (++i; i < css.size() && css[i] != quote; ++i) {
                if (css[i] == '\\')
                    ++i;
            }
            auto content = lowercase_ascii(css.substr(start, std::min(i, css.size()) - start));
            auto first = content.find_first_not_of(" \t\n\r\f");
            auto is_data = first != std::string::npos && std::string_view(content).substr(first).starts_with("data:") && content.find('\\') == std::string::npos;
            code += is_data ? "\"d\"" : "\"x\"";
            continue;
        }
        if (c == '\\')
            return std::string("A theme an AI makes cannot use CSS escapes outside strings.");
        code += c;
    }
    code = lowercase_ascii(code);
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

static bool is_private_ipv4(std::string_view host)
{
    unsigned parts[4] {};
    size_t index = 0;
    size_t digits = 0;
    unsigned value = 0;
    for (char c : host) {
        if (c >= '0' && c <= '9') {
            value = value * 10 + static_cast<unsigned>(c - '0');
            if (++digits > 3 || value > 255)
                return false;
        } else if (c == '.' && digits > 0 && index < 3) {
            parts[index++] = value;
            value = 0;
            digits = 0;
        } else {
            return false;
        }
    }
    if (index != 3 || digits == 0)
        return false;
    parts[3] = value;
    return parts[0] == 0 || parts[0] == 10 || parts[0] == 127 || (parts[0] == 169 && parts[1] == 254) || (parts[0] == 172 && parts[1] >= 16 && parts[1] <= 31) || (parts[0] == 192 && parts[1] == 168) || (parts[0] == 100 && parts[1] >= 64 && parts[1] <= 127);
}

bool is_public_web_address(std::string_view address)
{
    auto text = lowercase_ascii(address);
    if (!text.starts_with("https://"))
        return false;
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
    if (is_private_ipv4(host))
        return false;
    // NB: A host of digits alone, or in hexadecimal or octal parts, is an address in disguise.
    bool numeric = true;
    for (char c : host) {
        if (!((c >= '0' && c <= '9') || c == '.' || c == 'x' || (c >= 'a' && c <= 'f')))
            numeric = false;
    }
    if (numeric && host.find_first_of("0123456789") != std::string_view::npos && (host.starts_with("0") || host.find("0x") != std::string_view::npos || host.find('.') == std::string_view::npos))
        return false;
    return true;
}

}
