/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Vector.h>
#include <AK/kmalloc.h>

#include <QAccessible>
#include <QAccessibleInterface>
#include <QAccessibleWidget>
#include <QPointer>

namespace Superbird {

class WorkspaceSwitcher;

// The switcher paints its badges itself, so it tells assistive technology about them: a tab list with a tab per
// workspace and a button to add one, or, collapsed, the one button that opens the menu of them all.
class WorkspaceSwitcherAccessible final : public QAccessibleWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit WorkspaceSwitcherAccessible(WorkspaceSwitcher*);
    virtual ~WorkspaceSwitcherAccessible() override;

    virtual int childCount() const override;
    virtual QAccessibleInterface* child(int index) const override;
    virtual int indexOfChild(QAccessibleInterface const*) const override;
    virtual QAccessibleInterface* childAt(int x, int y) const override;

private:
    WorkspaceSwitcher* switcher() const;

    mutable Vector<QAccessible::Id> m_slot_ids;
};

class WorkspaceSlotAccessible final
    : public QAccessibleInterface
    , public QAccessibleActionInterface {
public:
    AK_ALLOC_WITH_KMALLOC;

    WorkspaceSlotAccessible(WorkspaceSwitcher*, int slot);
    virtual ~WorkspaceSlotAccessible() override;

    // QAccessibleInterface
    virtual bool isValid() const override;
    virtual QObject* object() const override { return m_object; }
    virtual QWindow* window() const override;
    virtual void* interface_cast(QAccessible::InterfaceType) override;
    virtual QAccessibleInterface* parent() const override;
    virtual QAccessibleInterface* child(int) const override { return nullptr; }
    virtual QAccessibleInterface* childAt(int, int) const override { return nullptr; }
    virtual QAccessibleInterface* focusChild() const override { return nullptr; }
    virtual int childCount() const override { return 0; }
    virtual int indexOfChild(QAccessibleInterface const*) const override { return -1; }
    virtual QString text(QAccessible::Text) const override;
    virtual void setText(QAccessible::Text, QString const&) override { }
    virtual QRect rect() const override;
    virtual QAccessible::Role role() const override;
    virtual QAccessible::State state() const override;

    // QAccessibleActionInterface
    virtual QStringList actionNames() const override;
    virtual void doAction(QString const& action_name) override;
    virtual QStringList keyBindingsForAction(QString const&) const override { return {}; }

private:
    bool is_workspace() const;

    QPointer<WorkspaceSwitcher> m_switcher;
    int m_slot { -1 };
    // NB: Qt's bridges want an object for every interface.
    QObject* m_object { nullptr };
};

QAccessibleInterface* workspace_switcher_accessibility_factory(QString const& class_name, QObject*);

}
