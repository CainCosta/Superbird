/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Noncopyable.h>
#include <AK/OwnPtr.h>
#include <AK/Types.h>

#include <QRegion>

class QWidget;

namespace Superbird::BackgroundBlur {

// Whether the desktop can blur behind a window now. On Wayland, the compositor says so through ext-background-effect-v1.
// On macOS it can, unless Reduce Transparency is on in the accessibility settings.
bool platform_can_blur();

// Called on the main thread whenever platform_can_blur() changes.
u64 on_platform_blur_changed(Function<void()>);
void remove_platform_blur_observer(u64);

// Lets what a child's native view leaves see-through show what is behind it. Nothing to do where Qt does that already.
void make_native_view_see_through(QWidget&);

// The blur behind one window.
class WindowBlur {
    AK_MAKE_NONCOPYABLE(WindowBlur);
    AK_MAKE_NONMOVABLE(WindowBlur);

public:
    static OwnPtr<WindowBlur> create(QWidget& window);
    virtual ~WindowBlur() = default;

    // Blurs what lies behind this region of the window, in the window's coordinates, from the window's next frame on.
    virtual void set_region(QRegion const&) = 0;

    // The window's native surface went away, or is about to.
    virtual void surface_lost() { }

protected:
    WindowBlur() = default;
};

}
