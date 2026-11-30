/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

namespace Superbird::SwipeNavigation {

// Whether the system lets a sideways scroll with two fingers go back and forward (macOS: System Settings > Trackpad >
// More Gestures > Swipe between pages, set to "Scroll left or right with two fingers" or "Swipe with two or three
// fingers"). Asked at the start of each gesture, so a change applies right away.
bool system_swipes_between_pages_with_scrolls();

// Whether the scroll event being handled is momentum that carries on after the fingers lifted, which Qt may report
// as the beginning of a scroll of its own.
bool current_scroll_event_is_momentum();

}
