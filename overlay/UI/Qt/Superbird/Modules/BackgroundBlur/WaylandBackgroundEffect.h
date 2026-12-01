/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Noncopyable.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>

#include <QRegion>

class QWindow;
struct ext_background_effect_manager_v1;
struct ext_background_effect_surface_v1;
struct wl_surface;

namespace Superbird::BackgroundBlur {

// The desktop compositor's ext-background-effect-v1 global, which blurs what lies behind chosen parts of a surface.
// https://wayland.app/protocols/ext-background-effect-v1
class WaylandBackgroundEffectManager {
    AK_MAKE_NONCOPYABLE(WaylandBackgroundEffectManager);
    AK_MAKE_NONMOVABLE(WaylandBackgroundEffectManager);

public:
    AK_ALLOC_WITH_KMALLOC;

    // Null off Wayland, or when the compositor has no such global. Bound once, for as long as the application runs.
    static WaylandBackgroundEffectManager* the();

    // The compositor can take back its blur at any time, and give it again.
    bool can_blur() const { return m_can_blur; }

    // Called on the main thread whenever can_blur() changes.
    u64 on_capabilities_changed(Function<void()>);
    void remove_capabilities_observer(u64);

    ext_background_effect_surface_v1* create_effect(wl_surface&);

private:
    explicit WaylandBackgroundEffectManager(ext_background_effect_manager_v1&);

    void capabilities_received(u32 flags);

    ext_background_effect_manager_v1& m_manager;
    bool m_can_blur { false };
    struct Observer {
        u64 id { 0 };
        Function<void()> callback;
    };
    Vector<Observer> m_observers;
    u64 m_next_observer_id { 1 };
};

// The blur behind one window's surface. A surface can have only one effect object, so each window has one of these, and
// it starts over whenever Qt gives the window a new surface.
class WaylandWindowBlur {
    AK_MAKE_NONCOPYABLE(WaylandWindowBlur);
    AK_MAKE_NONMOVABLE(WaylandWindowBlur);

public:
    AK_ALLOC_WITH_KMALLOC;

    WaylandWindowBlur() = default;
    ~WaylandWindowBlur();

    // Blurs what lies behind this region of the window, in the window's logical coordinates, from the surface's next
    // commit on. An empty region blurs nothing.
    void set_region(QWindow&, QRegion const&);

    // Stops the blur from the surface's next commit on.
    void clear();

    // The window's surface went away, or is about to. Its effect object goes with it.
    void surface_lost();

private:
    wl_surface* m_surface { nullptr };
    ext_background_effect_surface_v1* m_effect { nullptr };
    QRegion m_region;
};

}
