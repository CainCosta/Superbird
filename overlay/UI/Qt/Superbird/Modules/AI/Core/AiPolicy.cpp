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

}
