/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Icon.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/Superbird/Core/QtStdString.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsList.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>

#include <QApplication>
#include <QEvent>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QScrollArea>
#include <QScrollBar>
#include <QStackedWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <numbers>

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

enum class SectionIcon {
    Cog,
    Trash,
};

// A small icon drawn on a 16-point grid in the given color, like the pane's own.
static QIcon section_icon(SectionIcon kind, QColor const& color)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pixmap(16 * scale, 16 * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(color, 1.3, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        if (kind == SectionIcon::Cog) {
            // Eight teeth around a ring, with a hole in the middle.
            QPainterPath outline;
            constexpr int teeth = 8;
            constexpr qreal outer = 6.6, inner = 5.0, center = 8.0;
            for (int index = 0; index < teeth * 4; ++index) {
                auto angle = (index - 0.5) * std::numbers::pi * 2 / (teeth * 4);
                auto radius = (index % 4 == 0 || index % 4 == 1) ? outer : inner;
                QPointF point(center + radius * std::cos(angle), center + radius * std::sin(angle));
                if (index == 0)
                    outline.moveTo(point);
                else
                    outline.lineTo(point);
            }
            outline.closeSubpath();
            painter.drawPath(outline);
            painter.drawEllipse(QPointF(center, center), 2.0, 2.0);
        } else {
            // A lid with a handle, over a can with two lines.
            painter.drawLine(QPointF(2.5, 4.5), QPointF(13.5, 4.5));
            painter.drawPolyline(QPolygonF(QList<QPointF> { { 6, 4.5 }, { 6.5, 2.5 }, { 9.5, 2.5 }, { 10, 4.5 } }));
            painter.drawPolyline(QPolygonF(QList<QPointF> { { 4, 4.5 }, { 4.8, 13.5 }, { 11.2, 13.5 }, { 12, 4.5 } }));
            painter.drawLine(QPointF(6.8, 7), QPointF(7, 11));
            painter.drawLine(QPointF(9.2, 7), QPointF(9, 11));
        }
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

static Ladybird::Theme::PanelColors const& panel_colors(QWidget const& widget)
{
    return Ladybird::Theme::panel(Ladybird::Theme::chrome_palette(widget));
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

void SiteCustomizationsList::set_managing(bool managing)
{
    if (managing == m_managing)
        return;
    m_managing = managing;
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
        // NB: The scroll area stretches the list to fill it, as when the section takes the whole pane; the room left
        //     under the rows goes here rather than being spread between and inside them.
        m_layout->addStretch(1);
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

        if (m_managing) {
            auto* trash = new QToolButton(row);
            trash->setObjectName("SuperbirdAiIconButton");
            trash->setIcon(section_icon(SectionIcon::Trash, panel_colors(*this).muted));
            trash->setIconSize(QSize(16, 16));
            trash->setCursor(Qt::PointingHandCursor);
            trash->setAccessibleName(QString("Delete %1").arg(name));
            trash->setToolTip("Delete");
            QObject::connect(trash, &QToolButton::clicked, this, [this, id] {
                if (on_remove)
                    on_remove(id);
            });
            row_layout->addWidget(trash);
        }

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
    content->setContentsMargins(12, 8, 12, 6);
    content->setSpacing(2);

    // One quiet row: what the section is, and the cog that opens it to the whole pane.
    auto* heading = new QHBoxLayout;
    heading->setContentsMargins(4, 0, 0, 2);
    heading->setSpacing(8);
    m_title = new QLabel("Themes and scripts", this);
    m_title->setObjectName("SuperbirdAiSiteTitle");
    m_title->setTextFormat(Qt::PlainText);
    m_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    heading->addWidget(m_title, 1);
    m_cog = new QToolButton(this);
    m_cog->setObjectName("SuperbirdAiIconButton");
    m_cog->setCheckable(true);
    m_cog->setIconSize(QSize(16, 16));
    m_cog->setCursor(Qt::PointingHandCursor);
    m_cog->setAccessibleName("Manage themes and scripts");
    QObject::connect(m_cog, &QToolButton::clicked, this, [this](bool checked) { set_expanded(checked, true); });
    heading->addWidget(m_cog);
    content->addLayout(heading);

    // What was just deleted, with a way to put it back, or why a change may not last.
    m_notice = new QFrame(this);
    m_notice->setObjectName("SuperbirdAiToast");
    auto* notice_layout = new QHBoxLayout(m_notice);
    notice_layout->setContentsMargins(10, 6, 6, 6);
    notice_layout->setSpacing(8);
    m_notice_text = new QLabel(m_notice);
    m_notice_text->setTextFormat(Qt::PlainText);
    m_notice_text->setWordWrap(true);
    notice_layout->addWidget(m_notice_text, 1);
    m_notice_undo = new QPushButton("Undo", m_notice);
    m_notice_undo->setCursor(Qt::PointingHandCursor);
    m_notice_undo->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    QObject::connect(m_notice_undo, &QPushButton::clicked, this, [this] {
        m_notice->hide();
        if (!on_undo_remove)
            return;
        // NB: The deleted item is kept until it is back, so the person can try again.
        if (auto error = on_undo_remove(); !error.isEmpty())
            show_notice(QString("Couldn't put it back. %1").arg(error), true);
    });
    notice_layout->addWidget(m_notice_undo);
    m_notice->hide();
    content->addWidget(m_notice);
    m_notice_timer = new QTimer(this);
    m_notice_timer->setSingleShot(true);
    QObject::connect(m_notice_timer, &QTimer::timeout, m_notice, &QWidget::hide);

    m_views = new QStackedWidget(this);

    // The list of the site's items.
    m_list = new SiteCustomizationsList;
    m_list->on_set_enabled = [this](int64_t id, bool enabled) {
        if (on_set_enabled)
            on_set_enabled(id, enabled);
    };
    m_list->on_edit = [this](int64_t id) {
        // NB: The editor needs the room of the whole pane.
        set_expanded(true, true);
        open_editor(id);
    };
    m_list->on_remove = [this](int64_t id) {
        if (!on_remove)
            return;
        auto removed = on_remove(id);
        if (removed.name.isEmpty())
            return;
        auto text = QString("Deleted %1.").arg(removed.name);
        if (!removed.warning.isEmpty())
            text += " " + removed.warning;
        show_notice(text, true);
    };
    m_list->on_rows_changed = [this] {
        update_header();
        // NB: The rows are made again for every change, a switch flipped here included; the list stays where the person
        //     had scrolled it rather than following the focus to wherever it lands.
        QTimer::singleShot(0, m_scroll, [this, position = m_scroll_position] { m_scroll->verticalScrollBar()->setValue(position); });
        // NB: The scroll area measures itself by its rows, so it and this section are measured again.
        m_scroll->updateGeometry();
        m_views->updateGeometry();
        updateGeometry();
    };
    m_scroll = new RowsScrollArea;
    m_scroll->setObjectName("SuperbirdAiSiteScroll");
    // NB: A click between the rows leaves the focus where it was.
    m_scroll->setFocusPolicy(Qt::NoFocus);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setWidgetResizable(true);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_scroll->setWidget(m_list);
    m_views->addWidget(m_scroll);

    // The editor for one item's file.
    auto* editor_page = new QWidget;
    // NB: Left out of the size the stack asks for, so the section, closed, stays as tall as its rows.
    editor_page->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    auto* editor_layout = new QVBoxLayout(editor_page);
    editor_layout->setContentsMargins(4, 4, 0, 0);
    editor_layout->setSpacing(6);
    m_editor_title = new QLabel(editor_page);
    m_editor_title->setObjectName("SuperbirdAiSiteEditorTitle");
    m_editor_title->setTextFormat(Qt::PlainText);
    m_editor_title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    editor_layout->addWidget(m_editor_title);
    m_editor = new QPlainTextEdit(editor_page);
    m_editor->setObjectName("SuperbirdAiSiteEditor");
    m_editor->setAccessibleName("File");
    m_editor->setLineWrapMode(QPlainTextEdit::NoWrap);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->setTabStopDistance(m_editor->fontMetrics().horizontalAdvance(' ') * 4);
    editor_layout->addWidget(m_editor, 1);
    m_editor_note = create_detail(*editor_page);
    m_editor_note->setWordWrap(true);
    m_editor_note->hide();
    editor_layout->addWidget(m_editor_note);
    auto* editor_buttons = new QHBoxLayout;
    editor_buttons->setSpacing(6);
    auto* cancel = create_link(*editor_page, "Cancel");
    cancel->setToolTip("Close without saving");
    QObject::connect(cancel, &QPushButton::clicked, this, [this] { close_editor(); });
    editor_buttons->addWidget(cancel);
    editor_buttons->addStretch(1);
    m_try = new QPushButton("Try it", editor_page);
    m_try->setObjectName("SuperbirdAiSmallButton");
    m_try->setCursor(Qt::PointingHandCursor);
    m_try->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    m_try->setToolTip("Try it on the pages it names, without saving");
    QObject::connect(m_try, &QPushButton::clicked, this, [this] {
        if (SiteCustomizationsModule::has_trial() && SiteCustomizationsModule::trial_owner() == this)
            stop_trying();
        else
            try_editor();
    });
    editor_buttons->addWidget(m_try);
    m_save = new QPushButton("Save", editor_page);
    m_save->setObjectName("SuperbirdAiSmallButton");
    m_save->setCursor(Qt::PointingHandCursor);
    m_save->setAttribute(Qt::WA_LayoutUsesWidgetRect);
    m_save->setDefault(true);
    QObject::connect(m_save, &QPushButton::clicked, this, [this] { save_editor(); });
    editor_buttons->addWidget(m_save);
    editor_layout->addLayout(editor_buttons);
    m_views->addWidget(editor_page);

    content->addWidget(m_views, 1);

    // While the section takes the pane: the full page, for what the sidebar does not do.
    m_footer = new QWidget(this);
    auto* footer_layout = new QHBoxLayout(m_footer);
    footer_layout->setContentsMargins(0, 4, 0, 4);
    footer_layout->setSpacing(6);
    auto* open_all = create_link(*m_footer, "All themes and scripts");
    open_all->setToolTip("Versions, export and installing from an address are in Themes and Scripts");
    QObject::connect(open_all, &QPushButton::clicked, this, [this] {
        if (on_open_all)
            on_open_all();
    });
    footer_layout->addWidget(open_all);
    footer_layout->addStretch(1);
    m_footer->hide();
    content->addWidget(m_footer);
    outer->addLayout(content, 1);

    auto* divider = new QFrame(this);
    divider->setObjectName("SuperbirdAiDivider");
    divider->setFixedHeight(1);
    outer->addWidget(divider);

    update_icons();
}

SiteCustomizationsSidebarSection::~SiteCustomizationsSidebarSection()
{
    // NB: A file tried from here stops with the pane, as nothing is left to stop it.
    if (SiteCustomizationsModule::has_trial() && SiteCustomizationsModule::trial_owner() == this)
        SiteCustomizationsModule::set_trial({});
}

void SiteCustomizationsSidebarSection::set_site(SiteCustomizationsSite site, bool rows_changed)
{
    auto const& shown = m_list->site();
    if (!rows_changed && site.url == shown.url && site.host == shown.host && site.is_private == shown.is_private && site.themes_in_private_windows == shown.themes_in_private_windows) {
        m_list->set_favicon(AK::move(site.favicon));
        return;
    }
    // NB: Another site starts at the top of its list.
    m_scroll_position = site.url == m_list->site().url ? m_scroll->verticalScrollBar()->value() : 0;
    m_list->set_site(AK::move(site));
    update_try_button();
    if (!m_editing)
        return;
    auto const* item = SiteCustomizations::Store::the().model().find(m_editing);
    // NB: An item deleted elsewhere while its file is open here can no longer be saved.
    if (!item) {
        set_editor_note("This item was deleted. Copy anything you want to keep, then press Cancel.");
        return;
    }
    // NB: A file changed elsewhere, as by the AI, while it is open here unchanged shows the change.
    if (item->source != m_editing_source && !m_editor->document()->isModified() && !m_editor->isReadOnly()) {
        m_editing_source = item->source;
        m_editor->setPlainText(to_qstring(item->source));
        m_editor->document()->setModified(false);
    }
}

void SiteCustomizationsSidebarSection::set_expanded(bool expanded, bool by_person)
{
    if (expanded == m_expanded) {
        m_cog->setChecked(expanded);
        return;
    }
    m_expanded = expanded;
    m_cog->setChecked(expanded);
    m_cog->setToolTip(expanded ? QStringLiteral("Back to the AI") : QStringLiteral("Manage themes and scripts"));
    m_footer->setVisible(expanded);
    m_list->set_managing(expanded);
    // NB: Grown, it fills the pane in place of the conversation; otherwise it is as tall as its rows.
    setSizePolicy(QSizePolicy::Preferred, expanded ? QSizePolicy::Expanding : QSizePolicy::Maximum);
    // NB: The editor stays open behind the cog, so the person can go back to the AI and return to their edit.
    m_views->setCurrentIndex(expanded && m_editing ? 1 : 0);
    update_try_button();
    update_icons();
    updateGeometry();
    if (on_expanded_changed)
        on_expanded_changed(expanded, by_person);
}

QSize SiteCustomizationsSidebarSection::minimumSizeHint() const
{
    if (m_expanded)
        return QWidget::minimumSizeHint();
    // NB: Not only its preferred height, as the conversation under it would take that too: the section keeps its rows
    //     in sight, up to its cap, and the conversation has the rest.
    return { QWidget::minimumSizeHint().width(), std::min(sizeHint().height(), maximumHeight()) };
}

void SiteCustomizationsSidebarSection::refresh()
{
    m_scroll_position = m_scroll->verticalScrollBar()->value();
    m_list->refresh();
}

void SiteCustomizationsSidebarSection::changeEvent(QEvent* event)
{
    QWidget::changeEvent(event);
    // NB: The pane's style sheet changes with the appearance and the color theme, and the icons with it.
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::PaletteChange)
        update_icons();
    // NB: A try started in another window ends this one's, which shows when the person comes back.
    if (event->type() == QEvent::ActivationChange)
        update_try_button();
}

void SiteCustomizationsSidebarSection::update_try_button()
{
    auto trying = SiteCustomizationsModule::has_trial() && SiteCustomizationsModule::trial_owner() == this;
    m_try->setText(trying ? QStringLiteral("Stop trying") : QStringLiteral("Try it"));
}

void SiteCustomizationsSidebarSection::update_header()
{
    m_title->setToolTip(m_list->summary());
    m_cog->setAccessibleDescription(m_list->summary());
}

void SiteCustomizationsSidebarSection::update_icons()
{
    auto const& panel = panel_colors(*this);
    m_cog->setIcon(section_icon(SectionIcon::Cog, m_expanded ? Ladybird::Theme::accent() : panel.muted));
}

void SiteCustomizationsSidebarSection::show_notice(QString const& text, bool can_undo)
{
    m_notice_text->setText(text);
    m_notice_undo->setVisible(can_undo);
    m_notice->show();
    m_notice_timer->start(can_undo ? 8000 : 6000);
    updateGeometry();
}

void SiteCustomizationsSidebarSection::set_editor_note(QString const& text)
{
    m_editor_note->setText(text);
    m_editor_note->setVisible(!text.isEmpty());
}

void SiteCustomizationsSidebarSection::set_editor_busy(bool busy)
{
    // NB: Read-only while it saves, as what is saved is the text as it was when Save was pressed.
    m_editor->setReadOnly(busy);
    m_save->setEnabled(!busy);
    m_try->setEnabled(!busy);
}

void SiteCustomizationsSidebarSection::open_editor(int64_t id)
{
    // NB: The file already open comes back as the person left it, unsaved changes and all.
    if (m_editing && id == m_editing) {
        m_views->setCurrentIndex(1);
        m_editor->setFocus(Qt::OtherFocusReason);
        return;
    }
    if (m_editing && m_editor->document()->isModified()) {
        m_views->setCurrentIndex(1);
        set_editor_note("Save or cancel the changes to this file before editing another.");
        return;
    }
    auto const* item = SiteCustomizations::Store::the().model().find(id);
    if (!item)
        return;
    if (m_editing)
        stop_trying();
    m_editing = id;
    m_editing_source = item->source;
    ++m_save_generation;
    set_editor_busy(false);
    auto parsed = Sc::parse(item->kind, item->source);
    auto name = parsed.name.empty() ? QStringLiteral("Unnamed") : to_qstring(parsed.name);
    m_editor_title->setText(QString("Editing %1").arg(name));
    m_editor_title->setToolTip(name);
    m_editor->setPlainText(to_qstring(item->source));
    m_editor->document()->setModified(false);
    set_editor_note({});
    m_try->setText("Try it");
    m_views->setCurrentIndex(1);
    m_editor->setFocus(Qt::OtherFocusReason);
}

void SiteCustomizationsSidebarSection::close_editor()
{
    stop_trying();
    ++m_save_generation;
    m_editing = 0;
    m_editing_source.clear();
    set_editor_busy(false);
    m_editor->clear();
    set_editor_note({});
    m_views->setCurrentIndex(0);
}

static constexpr char const* CHANGED_ELSEWHERE = "This file changed since you opened it, perhaps by the AI. Copy your changes, press Cancel and open it again.";

void SiteCustomizationsSidebarSection::save_editor()
{
    auto const* item = SiteCustomizations::Store::the().model().find(m_editing);
    if (!item) {
        set_editor_note("This item was deleted, so it can't be saved.");
        return;
    }
    if (item->source != m_editing_source) {
        set_editor_note(CHANGED_ELSEWHERE);
        return;
    }
    auto text = to_std_string(m_editor->toPlainText());
    auto parsed = Sc::parse(item->kind, text);
    if (!parsed.error.empty()) {
        set_editor_note(to_qstring(parsed.error));
        return;
    }
    set_editor_note("Saving…");
    set_editor_busy(true);
    // NB: A script's libraries are read again only for the ones it did not ask for before.
    auto generation = ++m_save_generation;
    gather_libraries(parsed.requires_, item->libraries, [section = QPointer(this), generation, id = m_editing, text = AK::move(text)](bool ok, Libraries libraries, std::string error) {
        if (!section || generation != section->m_save_generation)
            return;
        section->set_editor_busy(false);
        if (!ok) {
            section->set_editor_note(to_qstring(error));
            return;
        }
        auto& store = Store::the();
        // NB: The libraries took a while, in which the file may have changed or gone.
        auto const* current = store.model().find(id);
        if (!current) {
            section->set_editor_note("This item was deleted, so it can't be saved.");
            return;
        }
        if (current->source != section->m_editing_source) {
            section->set_editor_note(CHANGED_ELSEWHERE);
            return;
        }
        auto outcome = store.update(id, text, MADE_BY_PERSON);
        if (!outcome.ok()) {
            section->set_editor_note(to_qstring(outcome.error));
            return;
        }
        auto stored = store.set_libraries(outcome.id, AK::move(libraries));
        section->close_editor();
        auto warning = !outcome.warning.empty() ? outcome.warning : stored.warning;
        section->show_notice(warning.empty() ? QStringLiteral("Saved.") : to_qstring("Saved. " + warning), false);
    });
}

// Tries the file on every page it names, without saving it, as about:customizations does. A theme restyles open pages at
// once, and a script runs the next time a page loads, so the tab last looked at is reloaded for it.
void SiteCustomizationsSidebarSection::try_editor()
{
    auto const* item = SiteCustomizations::Store::the().model().find(m_editing);
    if (!item)
        return;
    // NB: Nothing is tried from a private window, which keeps no scripts and shows only what normal windows try.
    if (m_list->site().is_private) {
        set_editor_note("Open the AI pane in a normal window to try a file.");
        return;
    }
    auto kind = item->kind;
    auto text = to_std_string(m_editor->toPlainText());
    auto parsed = Sc::parse(kind, text);
    if (!parsed.error.empty()) {
        set_editor_note(to_qstring(parsed.error));
        return;
    }
    // NB: A script runs on this window's tab, as it was when the person pressed Try it, if the script names its page.
    QPointer<Ladybird::Tab> window_tab = kind == Kind::Script && current_tab ? current_tab() : nullptr;
    auto start = [section = QPointer(this), id = m_editing, window_tab](Sc::Parsed const& parsed, std::string composed) {
        auto entries = SiteCustomizationsModule::trial_entries(parsed, AK::move(composed));
        Ladybird::Tab* tab = nullptr;
        if (window_tab) {
            auto url = window_tab->url().to_byte_string();
            if (Sc::applies(parsed.includes, parsed.excludes, std::string_view { url.characters(), url.length() }))
                tab = window_tab.data();
        }
        SiteCustomizationsModule::set_trial(AK::move(entries), id, section.data(), tab);
        if (tab)
            tab->view().reload();
        section->m_try->setText("Stop trying");
        section->set_editor_note("Trying it on the pages it names. Nothing is saved until you press Save.");
    };
    auto generation = ++m_try_generation;
    if (kind == Kind::Theme) {
        start(parsed, {});
        return;
    }
    set_editor_note("Getting ready to try it…");
    gather_libraries(parsed.requires_, item->libraries, [section = QPointer(this), generation, parsed, start](bool ok, Libraries libraries, std::string error) {
        if (!section || generation != section->m_try_generation)
            return;
        if (!ok) {
            section->set_editor_note(to_qstring(error));
            return;
        }
        start(parsed, Sc::compose_script(parsed, library_sources(libraries)));
    });
}

void SiteCustomizationsSidebarSection::stop_trying()
{
    // NB: A try whose libraries are still being read never starts.
    ++m_try_generation;
    m_try->setText("Try it");
    // The module reloads the tab a script was tried on.
    if (SiteCustomizationsModule::has_trial() && SiteCustomizationsModule::trial_owner() == this)
        SiteCustomizationsModule::set_trial({});
}

}
