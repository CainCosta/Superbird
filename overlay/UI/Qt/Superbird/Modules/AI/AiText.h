/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>

#include <QString>

#include <string>
#include <string_view>

namespace Superbird::Ai {

inline std::string to_std(String const& text)
{
    return std::string(text.bytes_as_string_view().characters_without_null_termination(), text.bytes().size());
}

inline std::string to_std(QString const& text)
{
    return text.toStdString();
}

inline QString to_qt(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

// What an AI is told when a page it asked about did not answer in time.
inline constexpr std::string_view PAGE_DID_NOT_ANSWER = "The page did not answer. It may still be loading; try again in a moment.";

}
