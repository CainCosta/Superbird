/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Icon.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/Superbird/Core/QtStdString.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsList.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Theme.h>

#include <QApplication>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace Superbird {

using namespace SiteCustomizations;
namespace Sc = Web::Superbird::SiteCustomization;

static constexpr int ROW_HEIGHT = 44;
static constexpr int NAME_WIDTH = 200;

// A scroll area as tall as the rows it holds, so its host decides where it starts to scroll.
class RowsScrollArea final : public QScrollArea {
public:
    using QScrollArea::QScrollArea;

    QSize sizeHint() const override
    {
        auto rows = widget() ? widget()->sizeHint() : QSize {};
        return { QScrollArea::sizeHint().width(), rows.height() + 2 * frameWidth() };
    }
    QSize minimumSizeHint() const override { return { 0, 44 }; }
};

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

QString describe_running(int themes, int scripts)
{
    QStringList parts;
    if (themes)
        parts << QString("%1 theme%2").arg(themes).arg(themes == 1 ? "" : "s");
    if (scripts)
        parts << QString("%1 script%2").arg(scripts).arg(scripts == 1 ? "" : "s");
    return parts.join(" and ");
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

static constexpr char const* ITEM_ID_PROPERTY = "superbird_item_id";

void SiteCustomizationsList::refresh()
{
    // NB: The switch that has the focus is made again with the rest, and the new one takes the focus, rather than the
    //     window passing it to its first control.
    QVariant focused_item;
    if (auto* focused = QApplication::focusWidget(); focused && isAncestorOf(focused))
        focused_item = focused->property(ITEM_ID_PROPERTY);

    while (auto* item = m_layout->takeAt(0)) {
        if (auto* widget = item->widget()) {
            // NB: Hidden now, as it is only deleted later and would otherwise still be drawn under the new rows. Not
            //     deleted at once, as the switch that changed the list may be the one asking for it.
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }

    auto finish = [this, focused_item] {
        // NB: Rows added to a widget that is already showing are only shown on a later pass of the event loop, and a
        //     layout leaves out rows that are not shown yet, so they are shown right away before a host measures them.
        for (int index = 0; index < m_layout->count(); ++index) {
            if (auto* row = m_layout->itemAt(index)->widget(); row && row->isHidden() && !row->testAttribute(Qt::WA_WState_ExplicitShowHide))
                row->show();
        }
        m_layout->activate();
        updateGeometry();
        if (focused_item.isValid()) {
            for (auto* toggle : findChildren<QCheckBox*>()) {
                if (toggle->isVisible() && toggle->property(ITEM_ID_PROPERTY) == focused_item) {
                    toggle->setFocus(Qt::OtherFocusReason);
                    break;
                }
            }
        }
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
    auto running = describe_running(themes, scripts);
    m_summary = running.isEmpty() ? QStringLiteral("Nothing runs on this site.") : QString("Running here: %1").arg(running);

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
        toggle->setProperty(ITEM_ID_PROPERTY, QVariant::fromValue<qlonglong>(id));
        QObject::connect(toggle, &QCheckBox::toggled, this, [this, id](bool enabled) {
            if (on_set_enabled)
                on_set_enabled(id, enabled);
        });
        row_layout->addWidget(toggle);

        m_layout->addWidget(row);
    }
    finish();
}

SiteCustomizationsSidebarSection::SiteCustomizationsSidebarSection(QWidget* parent)
    : QWidget(parent)
{
    setObjectName("SuperbirdAiSiteSection");
    setAccessibleName("Themes and Scripts for this site");
    // NB: As tall as its rows and no taller; the pane caps it at a third of its height, and the rows scroll past that.
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Maximum);

    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    auto* content = new QVBoxLayout;
    content->setContentsMargins(12, 10, 12, 6);
    content->setSpacing(2);

    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(4, 0, 0, 4);
    heading->setSpacing(8);
    m_favicon = new QLabel(this);
    m_favicon->setFixedSize(16, 16);
    m_favicon->setAlignment(Qt::AlignCenter);
    heading->addWidget(m_favicon);
    m_host_label = new QLabel(this);
    m_host_label->setObjectName("SuperbirdAiSiteHost");
    m_host_label->setTextFormat(Qt::PlainText);
    m_host_label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    heading->addWidget(m_host_label, 1);
    auto* new_with_ai = new QPushButton("New with AI", this);
    new_with_ai->setObjectName("SuperbirdAiSmallButton");
    new_with_ai->setCursor(Qt::PointingHandCursor);
    new_with_ai->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    new_with_ai->setToolTip("Ask the AI for a theme for this site");
    QObject::connect(new_with_ai, &QPushButton::clicked, this, [this] {
        if (on_new_with_ai)
            on_new_with_ai(m_list->site().host);
    });
    heading->addWidget(new_with_ai);
    auto* manage = create_link(*this, "Manage");
    manage->setAccessibleName("Manage all themes and scripts");
    manage->setToolTip("Open Themes and Scripts");
    QObject::connect(manage, &QPushButton::clicked, this, [this] {
        if (on_manage)
            on_manage();
    });
    heading->addWidget(manage);
    content->addLayout(heading);

    m_list = new SiteCustomizationsList;
    m_list->on_set_enabled = [this](int64_t id, bool enabled) {
        if (on_set_enabled)
            on_set_enabled(id, enabled);
    };
    m_list->on_edit = [this](int64_t id) {
        if (on_edit)
            on_edit(id);
    };
    m_list->on_rows_changed = [this] {
        update_header();
        // NB: The rows are made again for every change, a switch flipped here included; the list stays where the person
        //     had scrolled it rather than following the focus to wherever it lands.
        QTimer::singleShot(0, m_scroll, [this, position = m_scroll_position] { m_scroll->verticalScrollBar()->setValue(position); });
        // NB: The scroll area measures itself by its rows, so it and this section are measured again.
        m_scroll->updateGeometry();
        updateGeometry();
    };
    m_scroll = new RowsScrollArea(this);
    m_scroll->setObjectName("SuperbirdAiSiteScroll");
    // NB: A click between the rows leaves the focus where it was.
    m_scroll->setFocusPolicy(Qt::NoFocus);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setWidget(m_list);
    content->addWidget(m_scroll);
    outer->addLayout(content);

    auto* divider = new QFrame(this);
    divider->setObjectName("SuperbirdAiDivider");
    divider->setFixedHeight(1);
    outer->addWidget(divider);
}

void SiteCustomizationsSidebarSection::set_site(SiteCustomizationsSite site, bool rows_changed)
{
    auto const& shown = m_list->site();
    if (!rows_changed && site.url == shown.url && site.host == shown.host && site.is_private == shown.is_private && site.themes_in_private_windows == shown.themes_in_private_windows) {
        // NB: Only the icon or the colors changed (a page's icon arrives after it loads), which the header alone shows.
        m_list->set_favicon(AK::move(site.favicon));
        update_header();
        return;
    }
    // NB: Another site starts at the top of its list.
    m_scroll_position = site.url == m_list->site().url ? m_scroll->verticalScrollBar()->value() : 0;
    m_list->set_site(AK::move(site));
}

QSize SiteCustomizationsSidebarSection::minimumSizeHint() const
{
    // NB: Not only its preferred height, as the conversation under it would take that too: the section keeps its rows
    //     in sight, up to its cap, and the conversation has the rest.
    return { QWidget::minimumSizeHint().width(), std::min(sizeHint().height(), maximumHeight()) };
}

void SiteCustomizationsSidebarSection::refresh()
{
    m_scroll_position = m_scroll->verticalScrollBar()->value();
    m_list->refresh();
}

void SiteCustomizationsSidebarSection::update_header()
{
    auto const& site = m_list->site();
    m_host_label->setText(site.host.isEmpty() ? QStringLiteral("Themes and Scripts") : site.host);
    m_host_label->setToolTip(m_list->summary());
    auto const& favicon = site.favicon.isNull() ? Ladybird::create_chrome_icon(Ladybird::ChromeIcon::Globe, Ladybird::Theme::panel().muted) : site.favicon;
    m_favicon->setPixmap(favicon.pixmap(QSize(16, 16), devicePixelRatioF()));
}

}
