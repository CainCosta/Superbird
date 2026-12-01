/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/BackgroundBlur/WaylandBackgroundEffect.h>
#include <UI/Qt/WaylandRegistry.h>
#include <UI/Qt/WaylandWindow.h>

#include <QGuiApplication>
#include <QWidget>
#include <QWindow>

#include <wayland-client.h>

// NB: The generated listener functions cast the const away from the listeners they pass to libwayland.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wcast-qual"
#include <ext-background-effect-v1-client-protocol.h>
#pragma GCC diagnostic pop

namespace Superbird::BackgroundBlur {

WaylandBackgroundEffectManager* WaylandBackgroundEffectManager::the()
{
    static WaylandBackgroundEffectManager* const manager = []() -> WaylandBackgroundEffectManager* {
        auto registry = Ladybird::WaylandRegistry::create();
        if (!registry)
            return nullptr;
        auto* global = registry->bind<ext_background_effect_manager_v1>(ext_background_effect_manager_v1_interface, 1);
        if (!global)
            return nullptr;

        auto* manager = new WaylandBackgroundEffectManager(*global);

        // NB: The compositor sends the capabilities as soon as the global is bound. They are read on our own queue,
        //     and every later change on Qt's, on the main thread.
        registry->roundtrip();
        Ladybird::WaylandRegistry::move_to_qt_queue(global);
        // NB: An event that reached our queue before the move would stay there, and our queue goes with the registry.
        //     Another roundtrip dispatches it.
        registry->roundtrip();
        return manager;
    }();
    return manager;
}

WaylandBackgroundEffectManager::WaylandBackgroundEffectManager(ext_background_effect_manager_v1& manager)
    : m_manager(manager)
{
    static ext_background_effect_manager_v1_listener const listener {
        .capabilities = [](void* data, ext_background_effect_manager_v1*, uint32_t flags) {
            static_cast<WaylandBackgroundEffectManager*>(data)->capabilities_received(flags);
        },
    };
    ext_background_effect_manager_v1_add_listener(&m_manager, &listener, this);
}

void WaylandBackgroundEffectManager::capabilities_received(u32 flags)
{
    auto can_blur = (flags & EXT_BACKGROUND_EFFECT_MANAGER_V1_CAPABILITY_BLUR) != 0;
    if (can_blur == m_can_blur)
        return;
    m_can_blur = can_blur;

    // NB: An observer can go away while we tell the others.
    auto ids = Vector<u64> {};
    for (auto const& observer : m_observers)
        ids.append(observer.id);
    for (auto id : ids) {
        for (auto& observer : m_observers) {
            if (observer.id == id) {
                observer.callback();
                break;
            }
        }
    }
}

u64 WaylandBackgroundEffectManager::on_capabilities_changed(Function<void()> callback)
{
    auto id = m_next_observer_id++;
    m_observers.append({ id, move(callback) });
    return id;
}

void WaylandBackgroundEffectManager::remove_capabilities_observer(u64 id)
{
    m_observers.remove_all_matching([id](auto const& observer) { return observer.id == id; });
}

ext_background_effect_surface_v1* WaylandBackgroundEffectManager::create_effect(wl_surface& surface)
{
    return ext_background_effect_manager_v1_get_background_effect(&m_manager, &surface);
}

WaylandWindowBlur::~WaylandWindowBlur()
{
    surface_lost();
}

void WaylandWindowBlur::set_region(QRegion const& region)
{
    auto* window = m_window.windowHandle();
    if (!window)
        return;
    auto* manager = WaylandBackgroundEffectManager::the();
    auto* application = Ladybird::wayland_application();
    auto* compositor = application ? application->compositor() : nullptr;
    if (!manager || !compositor)
        return;

    auto* surface = Ladybird::wayland_surface_for_window(*window);
    if (surface != m_surface)
        surface_lost();
    if (!surface)
        return;

    if (!m_effect) {
        if (region.isEmpty())
            return;
        m_surface = surface;
        m_effect = manager->create_effect(*surface);
        m_region = {};
    }

    if (region == m_region)
        return;
    m_region = region;

    // NB: The blur region is double-buffered state of the surface, so it takes effect with the frame Qt commits next.
    auto* wayland_region = wl_compositor_create_region(compositor);
    for (auto const& rect : region)
        wl_region_add(wayland_region, rect.x(), rect.y(), rect.width(), rect.height());
    ext_background_effect_surface_v1_set_blur_region(m_effect, wayland_region);
    wl_region_destroy(wayland_region);
}

void WaylandWindowBlur::surface_lost()
{
    // NB: Destroying the effect object is allowed after its surface is gone, and removes the blur on the next commit
    //     while the surface remains.
    if (m_effect)
        ext_background_effect_surface_v1_destroy(m_effect);
    m_effect = nullptr;
    m_surface = nullptr;
    m_region = {};
}

bool platform_can_blur()
{
    auto* manager = WaylandBackgroundEffectManager::the();
    return manager && manager->can_blur();
}

u64 on_platform_blur_changed(Function<void()> callback)
{
    auto* manager = WaylandBackgroundEffectManager::the();
    return manager ? manager->on_capabilities_changed(move(callback)) : 0;
}

void remove_platform_blur_observer(u64 id)
{
    if (auto* manager = WaylandBackgroundEffectManager::the())
        manager->remove_capabilities_observer(id);
}

void make_native_view_see_through(QWidget&)
{
}

OwnPtr<WindowBlur> WindowBlur::create(QWidget& window)
{
    return make<WaylandWindowBlur>(window);
}

}
