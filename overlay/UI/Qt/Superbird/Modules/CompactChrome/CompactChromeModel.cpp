/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeModel.h>

namespace Superbird::CompactChrome {

void RevealModel::set_row(Row row)
{
    m_row = row;
    if (m_row.is_empty()) {
        // Nothing to show (the toolbar is in the sidebar, or the window is full screen), so nothing holds it either.
        m_pointer_hold = false;
        m_pointer_is_near = false;
        m_focus_hold = false;
    }
}

void RevealModel::set_hover_reveals(bool hover_reveals)
{
    m_hover_reveals = hover_reveals;
    if (!m_hover_reveals)
        m_pointer_hold = false;
}

// The page's top edge, across the row, and everything above it there: the tab strip, or the window's edge.
bool RevealModel::reveal_zone_contains(int x, int y) const
{
    if (m_row.is_empty())
        return false;
    return x >= m_row.x && x < m_row.x + m_row.width && y < m_row.y + REVEAL_ZONE_HEIGHT;
}

// The toolbar with a margin around it, and everything above it.
bool RevealModel::keep_zone_contains(int x, int y) const
{
    if (m_row.is_empty())
        return false;
    return x >= m_row.x - CONCEAL_MARGIN && x < m_row.x + m_row.width + CONCEAL_MARGIN && y < m_row.y + m_row.height + CONCEAL_MARGIN;
}

void RevealModel::pointer_moved(int x, int y, bool button_is_down)
{
    if (m_row.is_empty())
        return;

    if (is_shown()) {
        m_pointer_is_near = keep_zone_contains(x, y);
        // Focus brought it down, and the pointer came to it: it now stays until the pointer leaves, too.
        if (m_pointer_is_near && m_hover_reveals)
            m_pointer_hold = true;
        return;
    }

    // NB: A drag that runs up to the top of the page, such as a text selection, isn't headed for the toolbar.
    if (m_hover_reveals && !button_is_down && reveal_zone_contains(x, y)) {
        m_pointer_hold = true;
        m_pointer_is_near = true;
    }
}

void RevealModel::pointer_left_window()
{
    m_pointer_is_near = false;
}

void RevealModel::conceal_delay_elapsed(bool popup_is_open)
{
    // A menu or popover from the toolbar stays anchored to it, so the toolbar waits for it to close.
    if (!conceal_is_pending() || popup_is_open)
        return;
    m_pointer_hold = false;
}

void RevealModel::set_focus_within(bool focus_is_within, bool popup_is_open)
{
    if (m_row.is_empty())
        return;
    if (m_focus_hold == focus_is_within)
        return;
    m_focus_hold = focus_is_within;
    // Focus leaving for a popup of the toolbar's own (a menu, the downloads) keeps the toolbar down while it's open.
    if (!focus_is_within && ((m_pointer_is_near && m_hover_reveals) || popup_is_open))
        m_pointer_hold = true;
}

bool RevealModel::is_shown() const
{
    return !m_row.is_empty() && (m_pointer_hold || m_focus_hold);
}

bool RevealModel::conceal_is_pending() const
{
    return m_pointer_hold && !m_pointer_is_near && !m_focus_hold;
}

}
