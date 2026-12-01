/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeActions.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeModel.h>

#include <QObject>
#include <QPointer>
#include <QRect>

class QPointF;
class QTimer;
class QVariantAnimation;
class QWidget;

namespace Ladybird {
class BrowserWindow;
class Tab;
}

namespace Superbird {

class ModuleRegistry;

// Compact Chrome: the toolbar stops taking a row above the page. It slides down over the top of the page when the
// pointer reaches the page's top edge or keyboard focus goes to it (Cmd/Ctrl+L), and slides away once the pointer
// leaves. "Compact Chrome: Toggle Toolbar" gives a window its toolbar row back, and takes it away again.
//
// TabWidget hands the toolbar to a host widget of this module's (see TabWidget::set_toolbar_overlay_host()), and says
// where the toolbar's row would be. With everything in the sidebar, the toolbar is in the sidebar and stays there.
class CompactChromeModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = COMPACT_CHROME_MODULE_ID;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit CompactChromeModule(Ladybird::BrowserWindow&);
    virtual ~CompactChromeModule() override;

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool enabled) override;
    virtual void on_settings_changed() override;
    virtual void on_active_tab_changed(Ladybird::Tab*) override;

    bool can_toggle() const;
    void toggle();

private:
    bool is_enabled() const;
    void install();
    void uninstall();
    // Back to a hidden toolbar with no row, as before install().
    void reset_reveal();

    void row_changed(QRect);
    void pointer_moved(QPointF global_position, bool button_is_down);
    void pointer_left_window();
    void focus_changed();
    void conceal_delay_elapsed();
    void update();
    void animate_to(bool shown);
    void place();
    bool focus_is_in_toolbar() const;
    bool popup_is_open() const;
    void set_page_overlay_height(int);

    Ladybird::BrowserWindow& m_window;
    CompactChrome::RevealModel m_model;
    QRect m_row;
    qreal m_progress { 0 };
    bool m_shown { false };
    // The window's toolbar is back in its row, until the toggle command takes it away again.
    bool m_toolbar_pinned { false };

    QPointer<QWidget> m_host;
    QPointer<QObject> m_event_filter;
    QPointer<QTimer> m_conceal_timer;
    QPointer<QVariantAnimation> m_animation;
    QMetaObject::Connection m_focus_connection;
    QPointer<Ladybird::Tab> m_overlay_tab;
    int m_overlay_height { 0 };
};

}
