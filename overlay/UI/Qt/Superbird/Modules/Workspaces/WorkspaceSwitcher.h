/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Modules/Workspaces/WorkspaceModel.h>

#include <QIcon>
#include <QWidget>

class QMenu;

namespace Superbird {

// Draws a workspace's badge: its icon glyph (or the first letter of its name) in a rounded square, filled with its
// tint (or the accent when active and untinted).
QIcon workspace_badge_icon(Workspaces::Workspace const&, bool active, QPalette const&, int size = 16);

// The switcher at the bottom of the vertical tab sidebar: a badge per workspace and a "+" to add one. Narrower than
// all the badges (the collapsed rail), it shows the active badge only, which opens a menu of all of them.
class WorkspaceSwitcher final : public QWidget {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    explicit WorkspaceSwitcher(QWidget* parent = nullptr);

    void set_workspaces(std::vector<Workspaces::Workspace>, Workspaces::WorkspaceId active);

    Function<void(Workspaces::WorkspaceId)> on_activate;
    Function<void()> on_create;
    // Fills the context menu for a workspace (rename, icon, color, move, delete).
    Function<void(QMenu&, Workspaces::WorkspaceId)> on_build_menu;
    // Fills the menu the collapsed switcher shows.
    Function<void(QMenu&)> on_build_overview_menu;

    virtual QSize sizeHint() const override;
    virtual QSize minimumSizeHint() const override;

    // For the accessibility tree, which shows a button per slot: a workspace's badge, or the "+" after them. The
    // collapsed switcher has the one slot, which opens the menu of them all.
    std::vector<Workspaces::Workspace> const& workspaces() const { return m_workspaces; }
    Workspaces::WorkspaceId active_workspace() const { return m_active; }
    bool is_compact() const;
    int slot_count() const;
    int slot_at(QPoint) const;
    QRect slot_rect(int slot) const;
    QString slot_name(int slot) const;
    void press_slot(int slot);
    void show_menu_for_slot(int slot, QPoint const& global_position);

private:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void leaveEvent(QEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual bool event(QEvent*) override;

    std::vector<Workspaces::Workspace> m_workspaces;
    Workspaces::WorkspaceId m_active { 0 };
    int m_hovered_slot { -1 };

    void notify_accessibility_of_slots();
    bool m_accessible_slots_compact { false };
};

}
