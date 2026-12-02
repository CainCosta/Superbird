/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Popover.h>

#include <QIcon>
#include <QString>

#include <cstdint>
#include <string>

class QLabel;
class QPushButton;
class QVBoxLayout;
class QWidget;

namespace Superbird {

// The popup of the Themes and Scripts button on the toolbar, the way a style extension's popup works in other browsers:
// the themes and scripts written for the site of the current page, each with a switch, and ways to start a new one or
// manage them all in about:customizations.
class SiteCustomizationsPopover final : public Ladybird::Popover {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsPopover(QWidget* parent);

    struct Page {
        // Empty for a page that is not from a website, where themes and scripts never run.
        std::string url;
        QString host;
        QIcon favicon;
        bool is_private { false };
        bool themes_in_private_windows { false };
    };
    void set_page(Page);
    // Reads the list again, for a change made anywhere: here, in about:customizations or by an AI app.
    void refresh();
    void update_chrome_style(QPalette const&);

    // The person switched an item on or off.
    Function<void(int64_t id, bool enabled)> on_set_enabled;
    Function<void(int64_t id)> on_edit;
    Function<void(bool is_script)> on_new;
    Function<void()> on_manage;

private:
    void rebuild_rows();
    void fit_to_page();

    Page m_page;
    QLabel* m_favicon { nullptr };
    QLabel* m_host_label { nullptr };
    QLabel* m_summary_label { nullptr };
    QWidget* m_rows { nullptr };
    QVBoxLayout* m_rows_layout { nullptr };
    QPushButton* m_new_theme_link { nullptr };
    QPushButton* m_new_script_link { nullptr };
};

}
