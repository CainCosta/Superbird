/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <string_view>

namespace Superbird {

// Lowercases A-Z only. Every other byte, UTF-8 included, is left as it is, whatever the locale.
constexpr char ascii_lowercase(char c)
{
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

constexpr char ascii_lower_byte(char c)
{
    return ascii_lowercase(c);
}

// <cctype>'s classes, for ASCII only. Under a UTF-8 locale macOS takes bytes 0x80 and up for Latin-1 there, so 0xA0
// (inside "à") would count as a space and 0xC3 as a letter.
constexpr bool is_ascii_space_byte(char c)
{
    return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r';
}

constexpr bool is_ascii_alpha_byte(char c)
{
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

constexpr bool is_ascii_alnum_byte(char c)
{
    return is_ascii_alpha_byte(c) || (c >= '0' && c <= '9');
}

inline std::string ascii_lowercase(std::string_view text)
{
    std::string result(text);
    for (auto& c : result)
        c = ascii_lowercase(c);
    return result;
}

}
