/*
 * Copyright (c) 2026, Sidelady contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Modules/TreeTabs/TreeTabModel.h>

#include <QAbstractScrollArea>
#include <QAccessible>
#include <QColor>
#include <QPoint>
#include <QPointer>
#include <QRect>

class QAction;
class QContextMenuEvent;
class QLineEdit;
class QKeyEvent;
class QMouseEvent;
class QPaintEvent;
class QResizeEvent;
class QTimer;
class QWheelEvent;

namespace Ladybird {

class Tab;
class TreeTabController;

// The color a branch tag is drawn in (an invalid color for no tag).
QColor branch_color_to_qcolor(BranchColor);

// Native Qt6 tree-style sidebar widget styled directly with Ladybird::Theme and ChromeStyle.
class TreeTabView final : public QAbstractScrollArea {
    Q_OBJECT

public:
    AK_ALLOC_WITH_KMALLOC;

    explicit TreeTabView(TreeTabController& controller, QWidget* parent = nullptr);
    virtual ~TreeTabView() override;

    void rebuild_rows();
    void update_chrome_style();
    void set_collapsed_rail(bool collapsed_rail);
    void ensure_tab_visible(Tab const* tab);
    void focus_filter();

    virtual QSize sizeHint() const override;
    virtual QSize minimumSizeHint() const override;

    // What the accessibility tree is told about: the tabs the view shows, pinned ones first.
    struct ShownTab {
        Tab* tab { nullptr };
        bool is_pinned { false };
        int index { -1 }; // pinned index or visible row index
    };
    Vector<ShownTab> shown_tabs() const;
    Optional<ShownTab> shown_tab_for(Tab const*) const;
    Optional<ShownTab> shown_tab_at(QPoint const& viewport_pos) const;
    QRect shown_tab_rect(ShownTab const&) const;
    VisibleTreeRow const* row_for(ShownTab const&) const;
    void show_context_menu_for(ShownTab const&, QPoint const& global_position);
    QAccessibleInterface* accessible_item_for(Tab&) const;
    // A tab's title or state changed, which its item names and describes.
    void notify_accessibility_of_tab_changes();
    // Where a row can be seen: under the pinned tiles, which the rows scroll beneath.
    QRect visible_tree_area() const;
    QLineEdit* filter_field() const { return m_filter_field; }
    TreeTabController& controller() const { return m_controller; }

protected:
    virtual void paintEvent(QPaintEvent*) override;
    virtual void resizeEvent(QResizeEvent*) override;
    virtual void mousePressEvent(QMouseEvent*) override;
    virtual void mouseMoveEvent(QMouseEvent*) override;
    virtual void mouseReleaseEvent(QMouseEvent*) override;
    virtual void mouseDoubleClickEvent(QMouseEvent*) override;
    virtual void leaveEvent(QEvent*) override;
    virtual void contextMenuEvent(QContextMenuEvent*) override;
    virtual void keyPressEvent(QKeyEvent*) override;
    virtual void wheelEvent(QWheelEvent*) override;

private:
    struct PinnedLayout {
        Vector<Tab*> tabs;
        int columns { 4 };
        int tile_width { 0 };
        int total_height { 0 };
    };

    enum class RowHitPart : u8 {
        None,
        Row,
        Twisty,
        AudioButton,
        CloseButton,
    };

    struct HitResult {
        bool is_pinned { false };
        int index { -1 }; // pinned index or visible row index
        RowHitPart part { RowHitPart::None };
    };

    PinnedLayout compute_pinned_layout() const;
    QRect pinned_tile_rect(PinnedLayout const&, int index) const;
    QRect tree_row_rect(int row_index, int pinned_height) const;
    QRect tab_card_rect(QRect const& row_rect, size_t depth) const;
    QRect twisty_rect_for_row(QRect const& row_rect, size_t depth) const;
    QRect close_button_rect_for_row(QRect const& row_rect) const;
    QRect audio_button_rect_for_row(QRect const& row_rect, bool has_close_button) const;

    HitResult hit_test(QPoint const& viewport_pos) const;
    Tab* tab_for_hit(HitResult const&) const;
    int row_index_at_y(int viewport_y, int pinned_height) const;
    void update_scrollbars();
    void update_size_hint();
    int filter_bar_height() const;
    void update_drop_target(QPoint const& viewport_pos);
    void clear_drag_state();
    void update_hover_from_cursor();
    enum class RefreshTooltip {
        IfChanged,
        Always,
    };
    bool set_hover(HitResult const&, RefreshTooltip = RefreshTooltip::IfChanged);
    void update_loading_timer();

    void paint_pinned_region(QPainter&, PinnedLayout const&, QPalette const&);
    void paint_tree_row(QPainter&, int row_index, QRect const& row_rect, QPalette const&);
    void paint_drop_indicator(QPainter&, int pinned_height);

    virtual bool eventFilter(QObject*, QEvent*) override;
    void update_filter_bar();

    TreeTabController& m_controller;
    QLineEdit* m_filter_field { nullptr };
    QAction* m_filter_search_action { nullptr };
    Vector<VisibleTreeRow> m_rows;
    bool m_collapsed_rail { false };
    int m_size_hint_height { -1 };

    HitResult m_hover {};
    Optional<TreeNodeId> m_pressed_node_id;
    QPoint m_press_pos;
    bool m_dragging { false };
    bool m_drag_include_subtree { true };
    Optional<int> m_drop_row_index;
    TreeDropPosition m_drop_position { TreeDropPosition::Below };

    QTimer* m_auto_expand_timer { nullptr };
    Optional<TreeNodeId> m_auto_expand_node_id;
    QTimer* m_loading_repaint_timer { nullptr };

    void forget_accessible_items(bool all);
    void notify_accessibility_of_new_rows();
    mutable HashMap<Tab const*, QAccessible::Id> m_accessible_item_ids;
};

}
