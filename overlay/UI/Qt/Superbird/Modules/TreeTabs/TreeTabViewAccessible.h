/*
 * Copyright (c) 2026, Sidelady contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>

#include <QAccessible>
#include <QAccessibleInterface>
#include <QAccessibleWidget>
#include <QPointer>

namespace Ladybird {

class Tab;
class TreeTabView;

// The tree paints its rows itself, so it tells assistive technology about them: it's a tab list (as a tab bar is),
// with the filter field and then a tab for each pinned tile and each row it shows.
class TreeTabViewAccessible final : public QAccessibleWidget {
public:
    AK_ALLOC_WITH_KMALLOC;

    explicit TreeTabViewAccessible(TreeTabView*);

    virtual int childCount() const override;
    virtual QAccessibleInterface* child(int index) const override;
    virtual int indexOfChild(QAccessibleInterface const*) const override;
    virtual QAccessibleInterface* childAt(int x, int y) const override;
    virtual QAccessibleInterface* focusChild() const override;
    virtual QString text(QAccessible::Text) const override;

private:
    TreeTabView* view() const;
};

class TreeTabItemAccessible final
    : public QAccessibleInterface
    , public QAccessibleActionInterface {
public:
    AK_ALLOC_WITH_KMALLOC;

    TreeTabItemAccessible(TreeTabView*, Tab*);
    virtual ~TreeTabItemAccessible() override;

    Tab* tab() const { return m_tab; }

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
    virtual QAccessible::Role role() const override { return QAccessible::PageTab; }
    virtual QAccessible::State state() const override;

    // QAccessibleActionInterface
    virtual QStringList actionNames() const override;
    virtual void doAction(QString const& action_name) override;
    virtual QStringList keyBindingsForAction(QString const&) const override { return {}; }

private:
    QPointer<TreeTabView> m_view;
    QPointer<Tab> m_tab;
    // NB: Qt's bridges want an object for every interface. The tab itself has an interface of its own, as a widget.
    QObject* m_object { nullptr };
};

QAccessibleInterface* tree_tab_accessibility_factory(QString const& class_name, QObject*);

}
