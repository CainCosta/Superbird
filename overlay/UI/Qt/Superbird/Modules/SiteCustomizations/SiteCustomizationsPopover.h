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
#include <QWidget>

#include <cstdint>
#include <string>

class QLabel;
class QPushButton;
class QVBoxLayout;

namespace Superbird {

// The page whose site a list is for: the list of the themes and scripts written for it.
struct SiteCustomizationsSite {
    // Empty for a page that is not from a website, where themes and scripts never run.
    std::string url;
    QString host;
    QIcon favicon;
    bool is_private { false };
    bool themes_in_private_windows { false };
};

// The themes and scripts written for a site, themes first, each with a switch and an Edit link. A plain widget, so the
// toolbar's popup and the AI pane can both hold it. Its rows take the object names of the site settings popover's style
// sheet (LadybirdSiteSettingsDetail, LadybirdPopoverLink, LadybirdPopoverSeparator); a host styles them with that sheet
// or its own.
class SiteCustomizationsList final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsList(QWidget* parent = nullptr);

    void set_site(SiteCustomizationsSite);
    SiteCustomizationsSite const& site() const { return m_site; }
    // Reads the list again, for a change made anywhere: here, in about:customizations or by an AI app.
    void refresh();
    // What runs on the page, in words, such as "Running here: 1 theme".
    QString const& summary() const { return m_summary; }

    // The person switched an item on or off.
    Function<void(int64_t id, bool enabled)> on_set_enabled;
    Function<void(int64_t id)> on_edit;
    // The rows were made again, so a host can fit itself to them.
    Function<void()> on_rows_changed;

private:
    void add_detail(QString const& text, int top_margin);

    SiteCustomizationsSite m_site;
    QString m_summary;
    QVBoxLayout* m_layout { nullptr };
};

// The popup of the Themes and Scripts button on the toolbar, the way a style extension's popup works in other browsers:
// the site, its list, and ways to start a new theme or script or manage them all in about:customizations.
class SiteCustomizationsPopover final : public Ladybird::Popover {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsPopover(QWidget* parent);

    void set_site(SiteCustomizationsSite);
    void refresh();
    void update_chrome_style(QPalette const&);

    Function<void(int64_t id, bool enabled)> on_set_enabled;
    Function<void(int64_t id)> on_edit;
    Function<void(bool is_script)> on_new;
    Function<void()> on_manage;

private:
    void update_heading();
    void fit_to_page();

    QLabel* m_favicon { nullptr };
    QLabel* m_host_label { nullptr };
    QLabel* m_summary_label { nullptr };
    SiteCustomizationsList* m_list { nullptr };
    QPushButton* m_new_theme_link { nullptr };
    QPushButton* m_new_script_link { nullptr };
};

}
