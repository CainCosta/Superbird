/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/String.h>
#include <AK/StringView.h>

#include <string>

namespace Superbird {

// Byte-for-byte copies of AK strings into std::string, for the modules' std-only models and stores.
inline std::string to_std_string(StringView text)
{
    return std::string(text.characters_without_null_termination(), text.length());
}

inline std::string to_std_string(String const& text)
{
    return to_std_string(text.bytes_as_string_view());
}

inline std::string to_std_string(ByteString const& text)
{
    return std::string(text.characters(), text.length());
}

}
