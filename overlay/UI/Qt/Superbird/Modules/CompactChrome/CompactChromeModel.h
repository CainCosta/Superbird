/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

namespace Superbird::CompactChrome {

// The pointer has to come this close to the top of the page to bring the toolbar down, so what a page keeps at its top
// stays in reach.
inline constexpr int REVEAL_ZONE_HEIGHT = 8;
// The pointer can stray this far past the toolbar for a moment without it going away.
inline constexpr int CONCEAL_MARGIN = 16;
// How long the pointer has to stay away before the toolbar goes.
inline constexpr int CONCEAL_DELAY_MS = 400;

// Where the toolbar's row would be, in the window's tab area, and so where it slides down to.
struct Row {
    int x { 0 };
    int y { 0 };
    int width { 0 };
    int height { 0 };

    bool is_empty() const { return width <= 0 || height <= 0; }
    bool operator==(Row const&) const = default;
};

// Whether the toolbar of a window in compact mode shows. Pure, so it is unit-tested on its own; the module feeds it the
// pointer, keyboard focus and open popups, and runs a timer while a conceal is pending.
//
// The toolbar comes down when the pointer reaches the top edge of the page (or anything above it), and stays while
// the pointer is over it or near it. Once the pointer leaves, it goes after CONCEAL_DELAY_MS, unless a popup from the
// toolbar is open then. It also shows for as long as keyboard focus is in it (Cmd/Ctrl+L, a new tab), and goes as soon
// as focus leaves, unless the pointer is over it.
class RevealModel {
public:
    void set_row(Row);
    Row const& row() const { return m_row; }

    // Whether the pointer at the page's top edge brings the toolbar down. Off, only focus does.
    void set_hover_reveals(bool);

    // The pointer moved over the window, at a point in the same coordinates as the row.
    void pointer_moved(int x, int y, bool button_is_down);
    void pointer_left_window();
    void conceal_delay_elapsed(bool popup_is_open);

    void set_focus_within(bool focus_is_within, bool popup_is_open);

    bool is_shown() const;
    // The pointer brought the toolbar down and has since left it, so it goes once the delay runs out.
    bool conceal_is_pending() const;

    bool reveal_zone_contains(int x, int y) const;
    bool keep_zone_contains(int x, int y) const;

private:
    Row m_row;
    bool m_hover_reveals { true };
    bool m_pointer_hold { false };
    bool m_pointer_is_near { false };
    bool m_focus_hold { false };
};

}
