/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Types.h>
#include <AK/kmalloc.h>

#include <QIcon>
#include <QString>
#include <QWidget>

#include <cstdint>
#include <string>

class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTimer;
class QToolButton;
class QVBoxLayout;

namespace Ladybird {

class Tab;

}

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

// The themes and scripts written for a site, themes first, each with a switch and an Edit link, and a trash button while
// the person manages them. Its rows take the object names LadybirdSiteSettingsDetail, LadybirdPopoverLink and
// SuperbirdAiIconButton; the widget that holds it styles them.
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
    // Rows with a trash button, as the person manages the site's items.
    void set_managing(bool);

    // The person switched an item on or off.
    Function<void(int64_t id, bool enabled)> on_set_enabled;
    Function<void(int64_t id)> on_edit;
    Function<void(int64_t id)> on_remove;
    // The rows were made again, so a host can fit itself to them.
    Function<void()> on_rows_changed;

private:
    void add_detail(QString const& text, int top_margin);

    SiteCustomizationsSite m_site;
    QString m_summary;
    QVBoxLayout* m_layout { nullptr };
    bool m_managing { false };
};

// The top of the AI pane: the themes and scripts of the current tab's site, and a line that parts it from the
// conversation. Its cog swaps the conversation for this section: each item then gets a trash button, and Edit opens the
// item's file in an editor right here. It takes its colors from the pane's style sheet, by its object names
// (SuperbirdAi...).
class SiteCustomizationsSidebarSection final : public QWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit SiteCustomizationsSidebarSection(QWidget* parent = nullptr);
    virtual ~SiteCustomizationsSidebarSection() override;

    // Shows the site's list, made again only for another site or when `rows_changed`, as after a change to the items.
    void set_site(SiteCustomizationsSite, bool rows_changed);
    void refresh();

    // Whether the section takes the whole pane, as the person manages the site's items.
    bool is_expanded() const { return m_expanded; }
    // `by_person` when the person asked, as by the cog or Edit.
    void set_expanded(bool, bool by_person = false);

    // As tall as its rows, up to the height its host allows (its maximum height); the rows scroll past that.
    virtual QSize minimumSizeHint() const override;

    Function<void(int64_t id, bool enabled)> on_set_enabled;
    // Deletes the item, and says what to tell the person: its name, and why it may come back after a restart.
    struct Removed {
        QString name;
        QString warning;
    };
    Function<Removed(int64_t id)> on_remove;
    // Puts back the item deleted last, and says why when it can't.
    Function<QString()> on_undo_remove;
    // The current web tab of the section's window, which a script being tried runs on.
    Function<Ladybird::Tab*()> current_tab;
    // Opens about:customizations, for what the section does not do: versions, export, installing from an address.
    Function<void()> on_open_all;
    // The section grew to take the whole pane, or gave it back.
    Function<void(bool expanded, bool by_person)> on_expanded_changed;

private:
    virtual void changeEvent(QEvent*) override;

    void update_header();
    void update_icons();
    void show_notice(QString const& text, bool can_undo);
    void open_editor(int64_t id);
    void close_editor();
    void save_editor();
    void try_editor();
    void stop_trying();
    void set_editor_note(QString const&);
    void set_editor_busy(bool);
    void update_try_button();

    QLabel* m_title { nullptr };
    QToolButton* m_cog { nullptr };
    QStackedWidget* m_views { nullptr };
    QScrollArea* m_scroll { nullptr };
    SiteCustomizationsList* m_list { nullptr };
    QWidget* m_footer { nullptr };
    QFrame* m_notice { nullptr };
    QLabel* m_notice_text { nullptr };
    QPushButton* m_notice_undo { nullptr };
    QTimer* m_notice_timer { nullptr };
    int m_scroll_position { 0 };
    bool m_expanded { false };

    // The editor, for one kept item.
    QLabel* m_editor_title { nullptr };
    QPlainTextEdit* m_editor { nullptr };
    QLabel* m_editor_note { nullptr };
    QPushButton* m_try { nullptr };
    QPushButton* m_save { nullptr };
    int64_t m_editing { 0 };
    // The file as it was opened, so a save never writes over a change made since, as by the AI.
    std::string m_editing_source;
    // Counts saves and tries, so an answer that comes after another was asked for, or the editor closed, is dropped.
    u64 m_save_generation { 0 };
    u64 m_try_generation { 0 };
};

}
