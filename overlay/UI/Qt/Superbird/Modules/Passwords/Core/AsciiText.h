/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cctype>
#include <string>
#include <string_view>

// Byte-wise text helpers. They change and class ASCII only, whatever the locale: under a UTF-8 locale macOS's
// <cctype> takes bytes 0x80 and up for Latin-1, so it would split or case-map UTF-8.
namespace Superbird::Passwords {

constexpr char lower_ascii_char(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + ('a' - 'A')) : c; }
constexpr char upper_ascii_char(char c) { return c >= 'a' && c <= 'z' ? static_cast<char>(c - ('a' - 'A')) : c; }
constexpr bool is_ascii_whitespace(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\v' || c == '\f' || c == '\r'; }

inline std::string ascii_lower(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (char c : text)
        out.push_back(lower_ascii_char(c));
    return out;
}

inline std::string ascii_upper(std::string_view text)
{
    std::string out;
    out.reserve(text.size());
    for (char c : text)
        out.push_back(upper_ascii_char(c));
    return out;
}

inline bool equals_ignoring_ascii_case(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (lower_ascii_char(a[i]) != lower_ascii_char(b[i]))
            return false;
    }
    return true;
}

inline std::string_view trim_whitespace(std::string_view text)
{
    while (!text.empty() && is_ascii_whitespace(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && is_ascii_whitespace(text.back()))
        text.remove_suffix(1);
    return text;
}

}
