/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>
#include <UI/Qt/Superbird/Modules/SwipeNavigation/SwipeNavigationModel.h>

#include <QPointer>

class QNativeGestureEvent;
class QObject;
class QTimer;
class QWheelEvent;

namespace Ladybird {
class BrowserWindow;
class WebContentView;
}

namespace Web {
enum class EventResult;
struct MouseEvent;
}

namespace Superbird {

class ModuleRegistry;
class SwipeIndicator;

inline constexpr StringView SWIPE_NAVIGATION_MODULE_ID = "swipe_navigation"sv;

// Swipe Navigation: a sideways swipe on a touchpad goes back or forward, as in Safari and Chrome, the way System
// Settings > Trackpad > More Gestures > Swipe between pages says: a two-finger scroll, a three-finger swipe, or either.
//
// A two-finger swipe goes back or forward only where the page has nothing to scroll sideways, or is already at its
// edge, so sideways scrollers (carousels, maps, code blocks) keep their scrolling. While the fingers move, an arrow
// slides in from the side of the page the swipe leads to, and fills in once letting go goes there.
class SwipeNavigationModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = SWIPE_NAVIGATION_MODULE_ID;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit SwipeNavigationModule(Ladybird::BrowserWindow&);
    virtual ~SwipeNavigationModule() override;

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool enabled) override;
    virtual void on_chrome_style_changed() override;

    // From the application's event filter. Returns whether the event was dealt with here and goes no further.
    bool handle_wheel_event(Ladybird::WebContentView&, QWheelEvent&);
    bool handle_native_gesture_event(Ladybird::WebContentView&, QNativeGestureEvent const&);

private:
    bool is_enabled() const;
    void install();
    void uninstall();

    void begin_gesture(Ladybird::WebContentView&);
    void listen_to_page_answers(Ladybird::WebContentView&);
    void page_answered(Ladybird::WebContentView const&, Web::MouseEvent const&, Web::EventResult);
    bool send_step_sideways_only(Ladybird::WebContentView&, QWheelEvent const&);
    void count_step_sent(QWheelEvent const&, bool sent_sideways_only);
    void finish_gesture(SwipeNavigation::SwipeTracker::Outcome);
    void navigate(Ladybird::WebContentView&, SwipeNavigation::Direction);
    void update_indicator();

    Ladybird::BrowserWindow& m_window;
    SwipeNavigation::SwipeTracker m_tracker;
    QPointer<Ladybird::WebContentView> m_gesture_view;
    Vector<QPointer<Ladybird::WebContentView>> m_listened_views;
    QPointer<QObject> m_event_filter;
    QPointer<SwipeIndicator> m_indicator;
    // How long a swipe that lifted waits for the page's last answers before it counts as one the page took.
    QPointer<QTimer> m_settle_timer;
    bool m_sending_step { false };
    // When the last swipe went back or forward, so that the momentum of its fingers starts no swipe of its own.
    double m_last_navigation_time_ms { -1 };
    double m_last_lift_time_ms { -1 };
};

}
