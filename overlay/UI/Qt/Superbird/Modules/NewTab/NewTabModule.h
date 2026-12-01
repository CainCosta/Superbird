/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

#include <QPointer>

class QAction;
class QToolButton;

namespace Ladybird {
class BrowserWindow;
}

namespace Superbird {

class ModuleRegistry;

// New Tab: about:newtab becomes a start page with a search field that can search any engine just once, the sites
// visited most, buttons to Bookmarks, History, Downloads and Passwords, and recently closed tabs and other workspaces.
// It also puts a Home button on the toolbar that goes to it. Switched off, the page is blank, as in Ladybird.
class NewTabModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = "new_tab"sv;
    static constexpr StringView FREQUENT_SITES_OPTION = "frequent_sites"sv;
    static constexpr StringView JUMP_TO_OPTION = "jump_to"sv;
    static constexpr StringView PICK_UP_OPTION = "pick_up"sv;
    static constexpr StringView HOME_BUTTON_OPTION = "home_button"sv;

    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit NewTabModule(Ladybird::BrowserWindow&);
    virtual ~NewTabModule() override;

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool) override;
    virtual void on_settings_changed() override;
    virtual void on_chrome_style_changed() override;

private:
    void update_home_button();
    void remove_home_button();

    Ladybird::BrowserWindow& m_window;
    QPointer<QAction> m_home_action;
    QPointer<QToolButton> m_home_button;
};

}
