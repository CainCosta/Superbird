/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Core/StdString.h>

#include <QString>
#include <string>
#include <string_view>

namespace Superbird {

// UTF-8 both ways between Qt and the modules' std::string text.
inline std::string to_std_string(QString const& text)
{
    auto utf8 = text.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

inline QString to_qstring(std::string_view text)
{
    return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size()));
}

}
