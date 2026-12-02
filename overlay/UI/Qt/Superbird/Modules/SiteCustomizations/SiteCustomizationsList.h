/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/kmalloc.h>

#include <QIcon>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <string>

class QLabel;
class QScrollArea;
class QVBoxLayout;

namespace Superbird {

// What runs, in words: "1 theme", "2 themes and 1 script", or empty when nothing does.
QString describe_running(int themes, int scripts);

// The page whose site a list is for: the list of the themes and scripts written for it.
struct SiteCustomizationsSite {
    // Empty for a page that is not from a website, where themes and scripts never run.
    std::string url;
    QString host;
    QIcon favicon;
    bool is_private { false };
    bool themes_in_private_windows { false };
};

// The themes and scripts written for a site, themes first, each with a switch and an Edit link. Its rows take the object
// names LadybirdSiteSettingsDetail and LadybirdPopoverLink; the widget that holds it styles them.
class SiteCustomizationsList final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsList(QWidget* parent = nullptr);

    void set_site(SiteCustomizationsSite);
    SiteCustomizationsSite const& site() const { return m_site; }
    // A new icon for the same site, which leaves the rows as they are.
    void set_favicon(QIcon icon) { m_site.favicon = AK::move(icon); }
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

// The top of the AI pane: the current tab's site, its themes and scripts, a way to ask the AI for a new theme and one to
// manage them all in about:customizations, and a line that parts it from the conversation. It takes its colors from the
// pane's style sheet, by its object names (SuperbirdAiSite...).
class SiteCustomizationsSidebarSection final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsSidebarSection(QWidget* parent = nullptr);

    // Shows the site's list, made again only for another site or when `rows_changed`, as after a change to the items.
    void set_site(SiteCustomizationsSite, bool rows_changed);
    void refresh();

    // As tall as its rows, up to the height its host allows (its maximum height); the rows scroll past that.
    virtual QSize minimumSizeHint() const override;

    Function<void(int64_t id, bool enabled)> on_set_enabled;
    Function<void(int64_t id)> on_edit;
    // "New with AI", with the site's host for the AI's message box.
    Function<void(QString const& host)> on_new_with_ai;
    Function<void()> on_manage;

private:
    void update_header();

    QLabel* m_favicon { nullptr };
    QLabel* m_host_label { nullptr };
    QScrollArea* m_scroll { nullptr };
    SiteCustomizationsList* m_list { nullptr };
    int m_scroll_position { 0 };
};

}
