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

inline std::string ascii_lowercase(std::string_view text)
{
    std::string result(text);
    for (auto& c : result)
        c = ascii_lowercase(c);
    return result;
}

}
