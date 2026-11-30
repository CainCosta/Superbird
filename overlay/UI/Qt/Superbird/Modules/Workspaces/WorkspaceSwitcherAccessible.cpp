/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Workspaces/WorkspaceSwitcher.h>
#include <UI/Qt/Superbird/Modules/Workspaces/WorkspaceSwitcherAccessible.h>

#include <QTimer>
#include <QWindow>

namespace Superbird {

QAccessibleInterface* workspace_switcher_accessibility_factory(QString const& class_name, QObject* object)
{
    if (class_name == QStringLiteral("Superbird::WorkspaceSwitcher")) {
        if (auto* switcher = qobject_cast<WorkspaceSwitcher*>(object))
            return new WorkspaceSwitcherAccessible(switcher);
    }
    return nullptr;
}

WorkspaceSwitcherAccessible::WorkspaceSwitcherAccessible(WorkspaceSwitcher* switcher)
    : QAccessibleWidget(switcher, QAccessible::PageTabList)
{
}

WorkspaceSwitcherAccessible::~WorkspaceSwitcherAccessible()
{
    for (auto id : m_slot_ids)
        QAccessible::deleteAccessibleInterface(id);
}

WorkspaceSwitcher* WorkspaceSwitcherAccessible::switcher() const
{
    return static_cast<WorkspaceSwitcher*>(widget());
}

int WorkspaceSwitcherAccessible::childCount() const
{
    return switcher()->slot_count();
}

QAccessibleInterface* WorkspaceSwitcherAccessible::child(int index) const
{
    if (index < 0 || index >= childCount())
        return nullptr;
    // A slot's interface only knows its place, and says whatever is there now.
    while (m_slot_ids.size() <= static_cast<size_t>(index)) {
        auto* item = new WorkspaceSlotAccessible(switcher(), static_cast<int>(m_slot_ids.size()));
        m_slot_ids.append(QAccessible::registerAccessibleInterface(item));
    }
    return QAccessible::accessibleInterface(m_slot_ids[static_cast<size_t>(index)]);
}

int WorkspaceSwitcherAccessible::indexOfChild(QAccessibleInterface const* child) const
{
    if (!child)
        return -1;
    auto id = QAccessible::uniqueId(const_cast<QAccessibleInterface*>(child));
    for (size_t i = 0; i < m_slot_ids.size(); ++i) {
        if (m_slot_ids[i] == id)
            return static_cast<int>(i) < childCount() ? static_cast<int>(i) : -1;
    }
    return -1;
}

QAccessibleInterface* WorkspaceSwitcherAccessible::childAt(int x, int y) const
{
    auto slot = switcher()->slot_at(switcher()->mapFromGlobal(QPoint(x, y)));
    return slot >= 0 ? child(slot) : nullptr;
}

WorkspaceSlotAccessible::WorkspaceSlotAccessible(WorkspaceSwitcher* switcher, int slot)
    : m_switcher(switcher)
    , m_slot(slot)
    , m_object(new QObject)
{
}

WorkspaceSlotAccessible::~WorkspaceSlotAccessible()
{
    delete m_object;
}

bool WorkspaceSlotAccessible::isValid() const
{
    return m_switcher && m_slot >= 0 && m_slot < m_switcher->slot_count();
}

bool WorkspaceSlotAccessible::is_workspace() const
{
    return isValid() && !m_switcher->is_compact() && m_slot < static_cast<int>(m_switcher->workspaces().size());
}

QWindow* WorkspaceSlotAccessible::window() const
{
    return m_switcher ? m_switcher->window()->windowHandle() : nullptr;
}

void* WorkspaceSlotAccessible::interface_cast(QAccessible::InterfaceType type)
{
    if (type == QAccessible::ActionInterface)
        return static_cast<QAccessibleActionInterface*>(this);
    return nullptr;
}

QAccessibleInterface* WorkspaceSlotAccessible::parent() const
{
    return m_switcher ? QAccessible::queryAccessibleInterface(m_switcher.data()) : nullptr;
}

QString WorkspaceSlotAccessible::text(QAccessible::Text type) const
{
    if (!isValid())
        return {};
    if (type == QAccessible::Name)
        return m_switcher->slot_name(m_slot);
    return {};
}

QRect WorkspaceSlotAccessible::rect() const
{
    if (!isValid())
        return {};
    auto rect = m_switcher->slot_rect(m_slot);
    return { m_switcher->mapToGlobal(rect.topLeft()), rect.size() };
}

QAccessible::Role WorkspaceSlotAccessible::role() const
{
    if (is_workspace())
        return QAccessible::PageTab;
    if (isValid() && m_switcher->is_compact())
        return QAccessible::ButtonMenu;
    return QAccessible::Button;
}

QAccessible::State WorkspaceSlotAccessible::state() const
{
    QAccessible::State state;
    if (!isValid()) {
        state.invalid = true;
        return state;
    }
    if (is_workspace()) {
        auto is_active = m_switcher->workspaces()[static_cast<size_t>(m_slot)].id == m_switcher->active_workspace();
        state.selectable = true;
        state.selected = is_active;
        state.checkable = true;
        state.checked = is_active;
    }
    if (m_switcher->is_compact())
        state.hasPopup = true;
    return state;
}

QStringList WorkspaceSlotAccessible::actionNames() const
{
    QStringList names { pressAction() };
    if (is_workspace() || (isValid() && m_switcher->is_compact()))
        names.append(showMenuAction());
    return names;
}

void WorkspaceSlotAccessible::doAction(QString const& action_name)
{
    if (!isValid())
        return;
    // NB: Pressing the collapsed switcher, or asking for a menu, runs a menu's event loop, which mustn't start from
    //     inside the call that asked for it.
    auto slot = m_slot;
    if (action_name == pressAction()) {
        QTimer::singleShot(0, m_switcher, [switcher = m_switcher, slot] {
            if (switcher)
                switcher->press_slot(slot);
        });
    } else if (action_name == showMenuAction()) {
        auto position = rect().center();
        QTimer::singleShot(0, m_switcher, [switcher = m_switcher, slot, position] {
            if (switcher)
                switcher->show_menu_for_slot(slot, position);
        });
    }
}

}
