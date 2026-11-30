/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationPlatform.h>

#import <AppKit/AppKit.h>

namespace Superbird::SwipeNavigation {

bool system_swipes_between_pages_with_scrolls()
{
    return [NSEvent isSwipeTrackingFromScrollEventsEnabled];
}

bool current_scroll_event_is_momentum()
{
    // NB: Qt hands a scroll to the widget while AppKit is still dispatching it.
    NSEvent* event = [NSApp currentEvent];
    return event && event.type == NSEventTypeScrollWheel && event.momentumPhase != NSEventPhaseNone;
}

}
