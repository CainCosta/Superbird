/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/Superbird/Core/QtStdString.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsPopover.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Theme.h>

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace Superbird {

using namespace SiteCustomizations;
namespace Sc = Web::Superbird::SiteCustomization;

// NB: The popup is drawn with the site settings popover's style sheet and object names, so it looks like the browser's
//     own popovers and follows the interface theme the same way.
static constexpr int POPOVER_WIDTH = 344;
static constexpr int ROW_HEIGHT = 44;
static constexpr int NAME_WIDTH = 200;

static void add_separator(QWidget& parent, QVBoxLayout& layout, int top_margin, int bottom_margin)
{
    layout.addSpacing(top_margin);
    auto* separator = new QFrame(&parent);
    separator->setObjectName("LadybirdPopoverSeparator");
    separator->setFixedHeight(1);
    auto* row = new QHBoxLayout;
    row->setContentsMargins(10, 0, 10, 0);
    row->addWidget(separator);
    layout.addLayout(row);
    layout.addSpacing(bottom_margin);
}

static QPushButton* create_link(QWidget& parent, QString const& text)
{
    auto* link = new QPushButton(text, &parent);
    link->setObjectName("LadybirdPopoverLink");
    link->setCursor(Qt::PointingHandCursor);
    // NB: The platform style lays out a push button by a frame of its own rather than by the button, which would make it
    //     overlap its neighbors.
    link->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    return link;
}

static QLabel* create_detail(QWidget& parent, QString const& text = {})
{
    auto* label = new QLabel(text, &parent);
    label->setObjectName("LadybirdSiteSettingsDetail");
    label->setTextFormat(Qt::PlainText);
    return label;
}

SiteCustomizationsPopover::SiteCustomizationsPopover(QWidget* parent)
    : Ladybird::Popover(parent)
{
    setAccessibleName("Themes and Scripts");
    card().setObjectName("LadybirdSiteSettingsPopover");
    card().setFixedWidth(POPOVER_WIDTH);

    auto* layout = new QVBoxLayout(&card());
    layout->setContentsMargins(6, 14, 6, 8);
    layout->setSpacing(0);

    // The site, and what runs on it.
    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(10, 0, 10, 0);
    heading->setSpacing(10);
    m_favicon = new QLabel(&card());
    m_favicon->setFixedSize(28, 28);
    m_favicon->setAlignment(Qt::AlignCenter);
    m_favicon->setObjectName("LadybirdSiteSettingsFavicon");
    heading->addWidget(m_favicon);
    auto* heading_text = new QVBoxLayout;
    heading_text->setSpacing(2);
    m_host_label = new QLabel(&card());
    m_host_label->setObjectName("LadybirdSiteSettingsHost");
    m_host_label->setTextFormat(Qt::PlainText);
    heading_text->addWidget(m_host_label);
    m_summary_label = create_detail(card());
    m_summary_label->setWordWrap(true);
    heading_text->addWidget(m_summary_label);
    heading->addLayout(heading_text, 1);
    layout->addLayout(heading);

    add_separator(card(), *layout, 12, 6);

    // One row for each theme or script written for the site. The rows are made again for each page shown.
    m_rows = new QWidget(&card());
    m_rows_layout = new QVBoxLayout(m_rows);
    m_rows_layout->setContentsMargins(0, 0, 0, 0);
    m_rows_layout->setSpacing(0);
    layout->addWidget(m_rows);

    add_separator(card(), *layout, 6, 2);

    auto* links = new QHBoxLayout;
    links->setContentsMargins(4, 0, 4, 0);
    links->setSpacing(0);
    m_new_theme_link = create_link(card(), "New theme");
    m_new_theme_link->setAccessibleName("New theme for this site");
    QObject::connect(m_new_theme_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_new)
            on_new(false);
    });
    links->addWidget(m_new_theme_link);
    m_new_script_link = create_link(card(), "New script");
    m_new_script_link->setAccessibleName("New script for this site");
    QObject::connect(m_new_script_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_new)
            on_new(true);
    });
    links->addWidget(m_new_script_link);
    links->addStretch(1);
    auto* manage_link = create_link(card(), "Manage all");
    manage_link->setAccessibleName("Manage all themes and scripts");
    QObject::connect(manage_link, &QPushButton::clicked, this, [this] {
        close();
        if (on_manage)
            on_manage();
    });
    links->addWidget(manage_link);
    layout->addLayout(links);
}

void SiteCustomizationsPopover::set_page(Page page)
{
    m_page = AK::move(page);
    refresh();
}

void SiteCustomizationsPopover::refresh()
{
    auto const is_web_page = !m_page.url.empty();
    m_host_label->setText(is_web_page && !m_page.host.isEmpty() ? m_page.host : QStringLiteral("Themes and Scripts"));
    auto const& favicon = m_page.favicon.isNull() ? Ladybird::create_chrome_icon(Ladybird::ChromeIcon::Globe, Ladybird::Theme::panel().muted) : m_page.favicon;
    m_favicon->setPixmap(favicon.pixmap(QSize(16, 16), devicePixelRatioF()));
    m_new_theme_link->setVisible(is_web_page);
    m_new_script_link->setVisible(is_web_page);
    rebuild_rows();
}

void SiteCustomizationsPopover::rebuild_rows()
{
    while (auto* item = m_rows_layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            // NB: Hidden now, as it is only deleted later and would otherwise still be drawn under the new rows.
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    if (m_page.url.empty()) {
        m_summary_label->setText("Themes and scripts work on websites.");
        auto* empty = create_detail(*m_rows, "Open a website to see or add the themes and scripts for it.");
        empty->setWordWrap(true);
        empty->setContentsMargins(10, 6, 10, 6);
        m_rows_layout->addWidget(empty);
        fit_to_page();
        return;
    }

    auto items = Store::the().model().written_for(m_page.url);
    auto themes = 0, scripts = 0;
    for (auto const* item : items) {
        if (!item->enabled)
            continue;
        if (m_page.is_private && (item->kind == Kind::Script || !m_page.themes_in_private_windows))
            continue;
        (item->kind == Kind::Theme ? themes : scripts)++;
    }
    QStringList parts;
    if (themes)
        parts << QString("%1 theme%2").arg(themes).arg(themes == 1 ? "" : "s");
    if (scripts)
        parts << QString("%1 script%2").arg(scripts).arg(scripts == 1 ? "" : "s");
    m_summary_label->setText(parts.isEmpty() ? QStringLiteral("Nothing runs on this site.") : QString("Running here: %1").arg(parts.join(" and ")));

    if (items.empty()) {
        auto* empty = create_detail(*m_rows, "No themes or scripts for this site yet. Start one below.");
        empty->setWordWrap(true);
        empty->setContentsMargins(10, 6, 10, 6);
        m_rows_layout->addWidget(empty);
        fit_to_page();
        return;
    }

    for (auto const* item : items) {
        auto id = item->id;
        auto parsed = Sc::parse(item->kind, item->source);
        auto name = parsed.name.empty() ? QStringLiteral("Unnamed") : to_qstring(parsed.name);

        auto* row = new QWidget(m_rows);
        row->setMinimumHeight(ROW_HEIGHT);
        auto* row_layout = new QHBoxLayout(row);
        row_layout->setContentsMargins(10, 4, 10, 4);
        row_layout->setSpacing(10);

        auto* text = new QVBoxLayout;
        text->setSpacing(1);
        auto* name_label = new QLabel(row);
        name_label->setTextFormat(Qt::PlainText);
        name_label->setText(name_label->fontMetrics().elidedText(name, Qt::ElideRight, NAME_WIDTH));
        name_label->setToolTip(name);
        text->addWidget(name_label);
        QStringList details;
        details << (item->kind == Kind::Theme ? QStringLiteral("Theme") : QStringLiteral("Script"));
        if (!item->made_by.empty() && item->made_by != MADE_BY_PERSON) {
            auto maker = to_qstring(item->made_by);
            if (maker.startsWith("ai:"))
                maker = maker.mid(3);
            details << QString("by %1").arg(maker);
        }
        if (m_page.is_private && (item->kind == Kind::Script || !m_page.themes_in_private_windows))
            details << QStringLiteral("off in private windows");
        text->addWidget(create_detail(*row, details.join(QStringLiteral(" · "))));
        row_layout->addLayout(text, 1);

        auto* edit = create_link(*row, "Edit");
        edit->setAccessibleName(QString("Edit %1").arg(name));
        QObject::connect(edit, &QPushButton::clicked, this, [this, id] {
            close();
            if (on_edit)
                on_edit(id);
        });
        row_layout->addWidget(edit);

        auto* toggle = new Ladybird::PopoverSwitch(row);
        toggle->setAccessibleName(QString("Turn %1 on or off").arg(name));
        toggle->setChecked(item->enabled);
        QObject::connect(toggle, &QCheckBox::toggled, this, [this, id](bool enabled) {
            if (on_set_enabled)
                on_set_enabled(id, enabled);
        });
        row_layout->addWidget(toggle);

        m_rows_layout->addWidget(row);
    }
    fit_to_page();
}

void SiteCustomizationsPopover::fit_to_page()
{
    // NB: Rows added to a popover that is already showing are only shown on a later pass of the event loop, and a layout
    //     leaves out rows that are not shown yet, so they are shown right away before the card is measured.
    for (int index = 0; index < m_rows_layout->count(); ++index) {
        if (auto* row = m_rows_layout->itemAt(index)->widget(); row && row->isHidden() && !row->testAttribute(Qt::WA_WState_ExplicitShowHide))
            row->show();
    }
    m_rows_layout->activate();
    card().layout()->activate();
    layout()->activate();
    adjustSize();
}

void SiteCustomizationsPopover::update_chrome_style(QPalette const& palette)
{
    setPalette(palette);
    setStyleSheet(Ladybird::ChromeStyle::site_settings_popover_style_sheet(palette));
}

}
