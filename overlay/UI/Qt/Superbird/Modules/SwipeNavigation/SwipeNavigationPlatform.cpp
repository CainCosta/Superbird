/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationPlatform.h>

namespace Superbird::SwipeNavigation {

// Elsewhere touchpad scrolls don't say how a swipe is meant to go, and Qt reports no swipe gestures, so there are none.
bool system_swipes_between_pages_with_scrolls()
{
    return false;
}

bool current_scroll_event_is_momentum()
{
    return false;
}

}
