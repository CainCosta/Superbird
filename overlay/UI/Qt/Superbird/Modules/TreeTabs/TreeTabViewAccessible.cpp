/*
 * Copyright (c) 2026, Sidelady contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Superbird/Modules/TreeTabs/TreeTabController.h>
#include <UI/Qt/Superbird/Modules/TreeTabs/TreeTabView.h>
#include <UI/Qt/Superbird/Modules/TreeTabs/TreeTabViewAccessible.h>

#include <QLineEdit>
#include <QTimer>
#include <QWindow>

namespace Ladybird {

QAccessibleInterface* tree_tab_accessibility_factory(QString const& class_name, QObject* object)
{
    if (class_name == QStringLiteral("Ladybird::TreeTabView")) {
        if (auto* view = qobject_cast<TreeTabView*>(object))
            return new TreeTabViewAccessible(view);
    }
    return nullptr;
}

TreeTabViewAccessible::TreeTabViewAccessible(TreeTabView* view)
    : QAccessibleWidget(view, QAccessible::PageTabList)
{
}

TreeTabView* TreeTabViewAccessible::view() const
{
    return static_cast<TreeTabView*>(widget());
}

static bool filter_field_is_shown(TreeTabView const& view)
{
    return view.filter_field() && !view.filter_field()->isHidden();
}

int TreeTabViewAccessible::childCount() const
{
    auto* view = this->view();
    return (filter_field_is_shown(*view) ? 1 : 0) + static_cast<int>(view->shown_tabs().size());
}

QAccessibleInterface* TreeTabViewAccessible::child(int index) const
{
    auto* view = this->view();
    if (index < 0)
        return nullptr;
    if (filter_field_is_shown(*view)) {
        if (index == 0)
            return QAccessible::queryAccessibleInterface(view->filter_field());
        --index;
    }
    auto tabs = view->shown_tabs();
    if (index >= static_cast<int>(tabs.size()))
        return nullptr;
    return view->accessible_item_for(*tabs[static_cast<size_t>(index)].tab);
}

int TreeTabViewAccessible::indexOfChild(QAccessibleInterface const* child) const
{
    if (!child)
        return -1;
    auto* view = this->view();
    auto offset = filter_field_is_shown(*view) ? 1 : 0;
    if (offset && child->object() == view->filter_field())
        return 0;
    if (child->role() != QAccessible::PageTab)
        return -1;
    auto tabs = view->shown_tabs();
    for (size_t i = 0; i < tabs.size(); ++i) {
        if (view->accessible_item_for(*tabs[i].tab) == child)
            return offset + static_cast<int>(i);
    }
    return -1;
}

QAccessibleInterface* TreeTabViewAccessible::childAt(int x, int y) const
{
    auto* view = this->view();
    auto global_position = QPoint(x, y);
    if (filter_field_is_shown(*view) && view->filter_field()->rect().contains(view->filter_field()->mapFromGlobal(global_position)))
        return QAccessible::queryAccessibleInterface(view->filter_field());
    auto viewport_position = view->viewport()->mapFromGlobal(global_position);
    if (!view->viewport()->rect().contains(viewport_position))
        return nullptr;
    auto shown = view->shown_tab_at(viewport_position);
    if (!shown.has_value())
        return nullptr;
    return view->accessible_item_for(*shown->tab);
}

QAccessibleInterface* TreeTabViewAccessible::focusChild() const
{
    auto* view = this->view();
    if (filter_field_is_shown(*view) && view->filter_field()->hasFocus())
        return QAccessible::queryAccessibleInterface(view->filter_field());
    if (!view->hasFocus())
        return nullptr;
    if (auto* tab = view->controller().window().current_tab(); tab && view->shown_tab_for(tab).has_value())
        return view->accessible_item_for(*tab);
    return nullptr;
}

QString TreeTabViewAccessible::text(QAccessible::Text type) const
{
    if (type == QAccessible::Name)
        return QStringLiteral("Tabs");
    return QAccessibleWidget::text(type);
}

TreeTabItemAccessible::TreeTabItemAccessible(TreeTabView* view, Tab* tab)
    : m_view(view)
    , m_tab(tab)
    , m_object(new QObject)
{
}

TreeTabItemAccessible::~TreeTabItemAccessible()
{
    delete m_object;
}

// Where the view shows the tab, or nothing when it doesn't (any more), which makes the item invalid.
static Optional<TreeTabView::ShownTab> shown_tab(QPointer<TreeTabView> const& view, QPointer<Tab> const& tab)
{
    if (!view || !tab)
        return {};
    return view->shown_tab_for(tab);
}

bool TreeTabItemAccessible::isValid() const
{
    return shown_tab(m_view, m_tab).has_value();
}

QWindow* TreeTabItemAccessible::window() const
{
    return m_view ? m_view->window()->windowHandle() : nullptr;
}

void* TreeTabItemAccessible::interface_cast(QAccessible::InterfaceType type)
{
    if (type == QAccessible::ActionInterface)
        return static_cast<QAccessibleActionInterface*>(this);
    return nullptr;
}

QAccessibleInterface* TreeTabItemAccessible::parent() const
{
    return m_view ? QAccessible::queryAccessibleInterface(m_view.data()) : nullptr;
}

QString TreeTabItemAccessible::text(QAccessible::Text type) const
{
    auto shown = shown_tab(m_view, m_tab);
    if (!shown.has_value())
        return {};

    if (type == QAccessible::Name)
        return m_tab->title().isEmpty() ? QStringLiteral("New Tab") : m_tab->title();

    if (type == QAccessible::Description) {
        QStringList details;
        if (shown->is_pinned)
            details.append(QStringLiteral("Pinned"));
        if (auto const* row = m_view->row_for(*shown)) {
            if (row->depth > 0)
                details.append(QStringLiteral("Level %1").arg(row->depth + 1));
            if (row->has_children && row->collapsed)
                details.append(row->descendant_count == 1 ? QStringLiteral("Collapsed, 1 tab inside") : QStringLiteral("Collapsed, %1 tabs inside").arg(row->descendant_count));
        }
        if (TreeTabController::tab_has_audio(*m_tab))
            details.append(QStringLiteral("Playing audio"));
        if (!m_tab->is_loaded())
            details.append(QStringLiteral("Not loaded"));
        return details.join(QStringLiteral(", "));
    }

    return {};
}

QRect TreeTabItemAccessible::rect() const
{
    auto shown = shown_tab(m_view, m_tab);
    if (!shown.has_value())
        return {};
    auto rect = m_view->shown_tab_rect(*shown);
    return { m_view->viewport()->mapToGlobal(rect.topLeft()), rect.size() };
}

QAccessible::State TreeTabItemAccessible::state() const
{
    QAccessible::State state;
    auto shown = shown_tab(m_view, m_tab);
    if (!shown.has_value()) {
        state.invalid = true;
        return state;
    }

    auto is_current = m_tab == m_view->controller().window().current_tab();
    state.selectable = true;
    state.selected = is_current;
    state.checkable = true;
    state.checked = is_current;
    state.focusable = true;
    state.focused = is_current && m_view->hasFocus();

    if (auto const* row = m_view->row_for(*shown); row && row->has_children) {
        state.expandable = true;
        state.expanded = !row->collapsed;
        state.collapsed = row->collapsed;
    }

    auto visible_area = shown->is_pinned ? m_view->viewport()->rect() : m_view->visible_tree_area();
    if (!visible_area.intersects(m_view->shown_tab_rect(*shown)))
        state.offscreen = true;
    return state;
}

QStringList TreeTabItemAccessible::actionNames() const
{
    // NB: Toggling a branch isn't offered: macOS calls it a press as well, and so couldn't tell it from going to the
    //     tab. The Collapse / Expand Current Branch command and the Left and Right keys still open and close one.
    return { pressAction(), showMenuAction() };
}

void TreeTabItemAccessible::doAction(QString const& action_name)
{
    auto shown = shown_tab(m_view, m_tab);
    if (!shown.has_value())
        return;

    if (action_name == pressAction()) {
        m_view->controller().activate_tab(*m_tab);
    } else if (action_name == toggleAction()) {
        if (auto const* row = m_view->row_for(*shown); row && row->has_children)
            m_view->controller().toggle_branch_collapsed(*m_tab);
    } else if (action_name == showMenuAction()) {
        // NB: The menu runs an event loop of its own, which mustn't start from inside the call that asked for it.
        auto rect = this->rect();
        QTimer::singleShot(0, m_view, [view = m_view, tab = m_tab, position = rect.center()] {
            if (!view || !tab)
                return;
            if (auto shown = view->shown_tab_for(tab); shown.has_value())
                view->show_context_menu_for(*shown, position);
        });
    }
}

}
