/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Theme.h>

#include <QPalette>
#include <QString>

class QWidget;

namespace Superbird::Passwords {

// The password dialog and popovers float over the chrome, so they take Ladybird's panel colors, which follow the
// browser's interface theme and color theme.

// Rules for the plain controls inside a password panel: labels, fields, combo boxes and their lists, buttons, check
// boxes, sliders, tab widgets and scroll areas. With an empty scope the rules carry no prefix, so a rule naming an
// object name in the same style sheet still wins over them.
QString panel_controls_style_sheet(Ladybird::Theme::PanelColors const&, QString const& scope = {});

// The chrome a password panel floats over: its parent's window. In a private window the palette is marked as private,
// and the panel colors it gives are dark whatever the interface theme, like that window's chrome.
QPalette chrome_palette_under(QWidget const& panel);
Ladybird::Theme::PanelColors const& panel_colors(QWidget const& panel);

// Qt's palette follows the system appearance on some platforms whatever the interface theme asks for, and whatever a
// style sheet leaves unstyled is drawn from it: the fill of a window, placeholder text, check box indicators. This gives
// the widget and every widget in it the interface theme's palette, as upstream's report review does, then the style
// sheet. Widgets added later take the palette from the style sheet's rules, or by calling this again.
void apply_panel_style(QWidget&, QString const& style_sheet);

}
