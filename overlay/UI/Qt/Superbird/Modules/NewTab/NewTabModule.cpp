/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibWebView/Settings.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabModule.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabPage.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WindowToolbar.h>

#include <QAction>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QToolButton>

namespace Superbird {

static constexpr Array<ModuleOption, 4> OPTIONS { {
    { .id = NewTabModule::FREQUENT_SITES_OPTION, .label = "Show frequently visited sites"sv, .description = "The sites you visit most, and the ones you pin. Hover a site to pin it or take it off."sv },
    { .id = NewTabModule::JUMP_TO_OPTION, .label = "Show Bookmarks, History, Downloads and Passwords buttons"sv },
    { .id = NewTabModule::PICK_UP_OPTION, .label = "Show recently closed tabs and other workspaces"sv },
    { .id = NewTabModule::HOME_BUTTON_OPTION, .label = "Show a Home button on the toolbar"sv, .description = "Goes to the New Tab page in the current tab."sv },
} };

ModuleInfo NewTabModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "New Tab"sv,
        .description = "A start page for new tabs and windows: search any engine just once, your most visited sites, quick buttons to Bookmarks and History, and tabs to pick up again. Switched off, new tabs are blank."sv,
        .enabled_by_default = true,
        .options = OPTIONS.span(),
        .shortcuts = {},
    };
}

void NewTabModule::register_actions(ModuleRegistry&)
{
    // NB: The page is the browser's for the whole run. While the module is off, it tells the page to stay blank.
    NewTabPage::register_page();
}

static QIcon create_home_icon(QColor color, int size)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pixmap(size * scale, size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        // NB: The house is drawn on a 16-point grid, scaled to the size asked for.
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(QPen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);

        QPainterPath house;
        house.moveTo(2.0, 7.5);
        house.lineTo(8.0, 2.25);
        house.lineTo(14.0, 7.5);
        house.moveTo(3.75, 6.25);
        house.lineTo(3.75, 13.75);
        house.lineTo(12.25, 13.75);
        house.lineTo(12.25, 6.25);
        house.moveTo(6.5, 13.75);
        house.lineTo(6.5, 9.5);
        house.lineTo(9.5, 9.5);
        house.lineTo(9.5, 13.75);
        painter.drawPath(house);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

NewTabModule::NewTabModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    update_home_button();
}

NewTabModule::~NewTabModule()
{
    remove_home_button();
}

void NewTabModule::on_enabled_changed(bool)
{
    update_home_button();
}

void NewTabModule::on_settings_changed()
{
    update_home_button();
}

void NewTabModule::on_chrome_style_changed()
{
    if (m_home_action)
        m_home_action->setIcon(create_home_icon(Ladybird::Theme::chrome(m_window).icon, Ladybird::TOOLBAR_ICON_SIZE));
}

void NewTabModule::update_home_button()
{
    auto wanted = ModuleRegistry::the().is_enabled(MODULE_ID) && WindowHost::module_option_is_on(MODULE_ID, HOME_BUTTON_OPTION);
    if (m_home_action) {
        m_home_action->setVisible(wanted);
        return;
    }

    // NB: The button is made with the window and stays for its life, only hiding, so that turning it off and on again
    //     keeps its place among the other module buttons.
    m_home_action = new QAction("Home", &m_window);
    m_home_action->setToolTip("Go to the New Tab page");
    QObject::connect(m_home_action, &QAction::triggered, &m_window, [this] {
        if (auto* tab = m_window.current_tab())
            tab->navigate(Ladybird::Application::settings().new_tab_page_url());
    });
    on_chrome_style_changed();
    m_home_action->setVisible(wanted);
    m_home_button = &m_window.toolbar().add_module_button(*m_home_action);
    m_home_button->setVisible(wanted);
}

void NewTabModule::remove_home_button()
{
    // NB: The button goes first, so that it never shows an action that is gone. Both are deleted right away: a deferred
    //     delete from a settings change would wait for an event loop level that never comes.
    delete m_home_button.data();
    delete m_home_action.data();
}

}
