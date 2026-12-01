/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QString>

#include <string>
#include <string_view>

namespace Superbird::Passwords {

// UTF-8 both ways, embedded NULs included.
inline QString to_qstr(std::string_view s)
{
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

inline std::string from_qstr(QString const& s)
{
    auto utf8 = s.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

}
