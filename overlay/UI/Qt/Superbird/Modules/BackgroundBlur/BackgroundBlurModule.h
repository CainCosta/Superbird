/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/OwnPtr.h>
#include <AK/StringView.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

#include <QPointer>
#include <QRegion>

class QObject;
class QWidget;

namespace Ladybird {
class BrowserWindow;
}

namespace Superbird {

class ModuleRegistry;

namespace BackgroundBlur {
class WindowBlur;
}

inline constexpr StringView BACKGROUND_BLUR_MODULE_ID = "background_blur"sv;

// Background Blur: the window's tab strip, toolbar and sidebar turn see-through, and the desktop blurs what lies behind
// them: the compositor through the ext-background-effect-v1 Wayland protocol, or AppKit's vibrancy on macOS. The page
// stays opaque.
//
// The chrome paints as it always does. Over it, a layer that takes no input fades every pixel of the chrome by the same
// amount, so whatever the chrome draws in whatever order, it all turns equally see-through. Where the compositor can't
// blur (X11, a compositor without the protocol, one that withdrew its blur, or Reduce Transparency on macOS), the chrome
// stays opaque.
class BackgroundBlurModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = BACKGROUND_BLUR_MODULE_ID;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    // Whether a window about to be made should get a surface with alpha. macOS gives a window one only as it's made.
    static bool wants_translucent_window();

    explicit BackgroundBlurModule(Ladybird::BrowserWindow&);
    virtual ~BackgroundBlurModule() override;

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool) override;
    virtual void on_settings_changed() override;
    virtual void on_chrome_style_changed() override;
    virtual void on_active_tab_changed(Ladybird::Tab*) override;

    // The chrome: all of the window but its pages and its rounded corners, in the window's coordinates.
    QRegion chrome_region();

    // From the fading layer as it paints, so the blur behind the window matches the chrome the frame shows.
    void chrome_painted(QRegion const& chrome);

    u8 chrome_opacity() const { return m_chrome_opacity; }

    // From the event filter.
    void window_shown();
    void chrome_changed();
    void surface_lost();

private:
    void update_state();
    bool decorations_are_in_surface() const;
    void watch_native_window();
    void install();
    void update_layers();
    enum class RepaintWindow : u8 {
        No,
        Yes,
    };
    void uninstall(RepaintWindow = RepaintWindow::Yes);

    Ladybird::BrowserWindow& m_window;
    Vector<QPointer<QWidget>> m_layers;
    // Children with native views that were made see-through for the layers, so they can be made solid again.
    Vector<QPointer<QWidget>> m_translucent_hosts;
    QPointer<QObject> m_event_filter;
    OwnPtr<BackgroundBlur::WindowBlur> m_blur;
    u64 m_capabilities_observer { 0 };
    u8 m_chrome_opacity { 255 };
};

}
