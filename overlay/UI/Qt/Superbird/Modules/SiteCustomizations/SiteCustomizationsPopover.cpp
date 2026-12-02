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

#include <algorithm>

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

// Whether an item runs in the page's window: a private window never runs scripts, and runs themes only when asked to.
static bool runs_in_window(Item const& item, SiteCustomizationsSite const& page)
{
    return !page.is_private || (item.kind == Kind::Theme && page.themes_in_private_windows);
}

SiteCustomizationsList::SiteCustomizationsList(QWidget* parent)
    : QWidget(parent)
{
    m_layout = new QVBoxLayout(this);
    m_layout->setContentsMargins(0, 0, 0, 0);
    m_layout->setSpacing(0);
}

void SiteCustomizationsList::set_site(SiteCustomizationsSite page)
{
    m_site = AK::move(page);
    refresh();
}

void SiteCustomizationsList::add_detail(QString const& text, int top_margin)
{
    auto* label = create_detail(*this, text);
    label->setWordWrap(true);
    label->setContentsMargins(10, top_margin, 10, 4);
    m_layout->addWidget(label);
}

void SiteCustomizationsList::refresh()
{
    while (auto* item = m_layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            // NB: Hidden now, as it is only deleted later and would otherwise still be drawn under the new rows. Not
            //     deleted at once, as the switch that changed the list may be the one asking for it.
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    auto finish = [this] {
        // NB: Rows added to a widget that is already showing are only shown on a later pass of the event loop, and a
        //     layout leaves out rows that are not shown yet, so they are shown right away before a host measures them.
        for (int index = 0; index < m_layout->count(); ++index) {
            if (auto* row = m_layout->itemAt(index)->widget(); row && row->isHidden() && !row->testAttribute(Qt::WA_WState_ExplicitShowHide))
                row->show();
        }
        m_layout->activate();
        updateGeometry();
        if (on_rows_changed)
            on_rows_changed();
    };

    if (m_site.url.empty()) {
        m_summary = QStringLiteral("Themes and scripts work on websites.");
        add_detail("Open a website to see or add the themes and scripts for it.", 6);
        finish();
        return;
    }

    auto items = Store::the().model().written_for(m_site.url);
    // Themes first, then scripts, each in the order they were made.
    std::stable_partition(items.begin(), items.end(), [](Item const* item) { return item->kind == Kind::Theme; });

    auto themes = 0, scripts = 0;
    for (auto const* item : items) {
        if (item->enabled && runs_in_window(*item, m_site))
            (item->kind == Kind::Theme ? themes : scripts)++;
    }
    QStringList parts;
    if (themes)
        parts << QString("%1 theme%2").arg(themes).arg(themes == 1 ? "" : "s");
    if (scripts)
        parts << QString("%1 script%2").arg(scripts).arg(scripts == 1 ? "" : "s");
    m_summary = parts.isEmpty() ? QStringLiteral("Nothing runs on this site.") : QString("Running here: %1").arg(parts.join(" and "));

    if (items.empty()) {
        add_detail("No themes or scripts for this site yet.", 6);
        finish();
        return;
    }

    Optional<Kind> section;
    for (auto const* item : items) {
        if (!section.has_value() || *section != item->kind) {
            section = item->kind;
            add_detail(item->kind == Kind::Theme ? QStringLiteral("Themes") : QStringLiteral("Scripts"), m_layout->count() ? 8 : 2);
        }
        auto id = item->id;
        auto parsed = Sc::parse(item->kind, item->source);
        auto name = parsed.name.empty() ? QStringLiteral("Unnamed") : to_qstring(parsed.name);

        auto* row = new QWidget(this);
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
        if (!parsed.version.empty())
            details << QString("v%1").arg(to_qstring(parsed.version));
        if (!item->made_by.empty() && item->made_by != MADE_BY_PERSON) {
            auto maker = to_qstring(item->made_by);
            if (maker.startsWith("ai:"))
                maker = maker.mid(3);
            details << QString("by %1").arg(maker);
        }
        if (!runs_in_window(*item, m_site))
            details << QStringLiteral("off in private windows");
        if (!details.isEmpty())
            text->addWidget(create_detail(*row, details.join(QStringLiteral(" · "))));
        row_layout->addLayout(text, 1);

        auto* edit = create_link(*row, "Edit");
        edit->setAccessibleName(QString("Edit %1").arg(name));
        QObject::connect(edit, &QPushButton::clicked, this, [this, id] {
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

        m_layout->addWidget(row);
    }
    finish();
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

    add_separator(card(), *layout, 12, 4);

    m_list = new SiteCustomizationsList(&card());
    m_list->on_set_enabled = [this](int64_t id, bool enabled) {
        if (on_set_enabled)
            on_set_enabled(id, enabled);
    };
    m_list->on_edit = [this](int64_t id) {
        close();
        if (on_edit)
            on_edit(id);
    };
    m_list->on_rows_changed = [this] {
        update_heading();
        fit_to_page();
    };
    layout->addWidget(m_list);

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

void SiteCustomizationsPopover::set_site(SiteCustomizationsSite page)
{
    m_list->set_site(AK::move(page));
}

void SiteCustomizationsPopover::refresh()
{
    m_list->refresh();
}

void SiteCustomizationsPopover::update_heading()
{
    auto const& page = m_list->site();
    auto is_web_page = !page.url.empty();
    m_host_label->setText(is_web_page && !page.host.isEmpty() ? page.host : QStringLiteral("Themes and Scripts"));
    auto const& favicon = page.favicon.isNull() ? Ladybird::create_chrome_icon(Ladybird::ChromeIcon::Globe, Ladybird::Theme::panel().muted) : page.favicon;
    m_favicon->setPixmap(favicon.pixmap(QSize(16, 16), devicePixelRatioF()));
    m_summary_label->setText(m_list->summary());
    m_new_theme_link->setVisible(is_web_page);
    m_new_script_link->setVisible(is_web_page);
}

void SiteCustomizationsPopover::fit_to_page()
{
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
