/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>

#include <QString>

class QWidget;

namespace Superbird {

// Asks the user to confirm an action in the chrome's own message popover, which drops from the top of the window like a
// sheet, instead of a platform dialog. `on_accept` runs only if they accept; `on_dismiss`, when given, runs if the
// question goes away any other way. The title and body are shown as plain text. Returns the popover, which the caller
// may close.
QWidget* ask_to_confirm(QWidget& window, QString const& title, QString const& body, QString const& accept_text, Function<void()> on_accept, Function<void()> on_dismiss = {});

}
