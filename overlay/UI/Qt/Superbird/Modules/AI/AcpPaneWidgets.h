/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <QAbstractButton>
#include <QColor>
#include <QFrame>
#include <QLayout>
#include <QPlainTextEdit>
#include <QString>
#include <QWidget>

#include <functional>
#include <optional>
#include <vector>

class QGridLayout;
class QLabel;
class QScrollArea;
class QTimer;
class QVBoxLayout;

namespace Superbird {

class OrbWidget;

// The smaller pieces of the AI pane. They draw with the interface theme's colors, read when they paint, so they follow the
// appearance and the color theme without being told.

// Lays its items out in rows, left to right, starting a new row when one is full: the pane's suggestions.
class FlowLayout final : public QLayout {
public:
    explicit FlowLayout(QWidget* parent, int spacing);
    ~FlowLayout() override;

    void addItem(QLayoutItem*) override;
    int count() const override { return static_cast<int>(m_items.size()); }
    QLayoutItem* itemAt(int index) const override;
    QLayoutItem* takeAt(int index) override;
    Qt::Orientations expandingDirections() const override { return {}; }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override { return arrange(QRect(0, 0, width, 0), false); }
    QSize minimumSize() const override;
    QSize sizeHint() const override { return minimumSize(); }
    void setGeometry(QRect const&) override;

private:
    int arrange(QRect const&, bool apply) const;

    std::vector<QLayoutItem*> m_items;
    int m_gap { 0 };
};

// The orb, centered, over a faint glow of the accent.
class OrbStage final : public QWidget {
public:
    static constexpr int ORB_SIZE = 88;

    explicit OrbStage(QWidget* parent = nullptr);

    OrbWidget& orb() { return *m_orb; }
    void set_glow(QColor);

    QSize sizeHint() const override { return { ORB_SIZE, ORB_SIZE }; }

private:
    void resizeEvent(QResizeEvent*) override;
    void paintEvent(QPaintEvent*) override;

    OrbWidget* m_orb { nullptr };
    QColor m_glow;
};

// The message box: Enter sends, Shift+Enter starts a new line, and it grows from one line to five as the person writes.
class InputBox final : public QPlainTextEdit {
public:
    explicit InputBox(std::function<void()> send);

    void fit_height();

private:
    void keyPressEvent(QKeyEvent*) override;
    void resizeEvent(QResizeEvent*) override;
    void changeEvent(QEvent*) override;

    std::function<void()> m_send;
};

// The button in the message box: an arrow that sends, a square that stops the agent, or a cross that gives up on a start.
class SendButton final : public QAbstractButton {
public:
    enum class Mode {
        Send,
        Stop,
        Cancel,
    };

    explicit SendButton(QWidget* parent = nullptr);

    void set_mode(Mode);
    Mode mode() const { return m_mode; }

    QSize sizeHint() const override { return { 30, 30 }; }

private:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;

    Mode m_mode { Mode::Send };
    bool m_hovered { false };
};

// The rounded field the message box and its button sit in, ringed with the accent while the box has the focus.
class ComposeBox final : public QFrame {
public:
    // Room around the field for the focus ring.
    static constexpr int RING = 3;

    ComposeBox(InputBox& input, SendButton& button, QWidget* parent = nullptr);

private:
    bool eventFilter(QObject*, QEvent*) override;
    void mousePressEvent(QMouseEvent*) override;
    void paintEvent(QPaintEvent*) override;

    InputBox& m_input;
};

// The list of earlier turns the "N earlier" button opens: each question, with the start of its answer under it. It lies
// over the top of the conversation, in the pane, and closes on a click outside it or Escape.
class EarlierList final : public QWidget {
public:
    struct Row {
        QString question;
        QString preview;
    };

    // `anchor` is the button that opens and closes the list; a click on it is left to it.
    EarlierList(QWidget& parent, QWidget& anchor);

    // Shows the list with its top left corner at `position`, in the parent, `width` wide.
    void show_rows(std::vector<Row> const&, QPoint position, int width);

    std::function<void(int index)> on_pick;

private:
    bool eventFilter(QObject*, QEvent*) override;
    void showEvent(QShowEvent*) override;
    void hideEvent(QHideEvent*) override;

    QWidget& m_anchor;
    QFrame* m_card { nullptr };
    QWidget* m_rows { nullptr };
    QVBoxLayout* m_rows_layout { nullptr };
};

// One version of a theme an agent offered: its name, a line on how it differs, and a few of its colors.
class ThemeOptionCard final : public QAbstractButton {
public:
    ThemeOptionCard(QString label, QString description, std::vector<QColor> swatches, QWidget* parent = nullptr);

    std::function<void(bool pointed_at)> on_pointed_at;

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override { return { 60, sizeHint().height() }; }

private:
    void paintEvent(QPaintEvent*) override;
    void enterEvent(QEnterEvent*) override;
    void leaveEvent(QEvent*) override;
    void focusInEvent(QFocusEvent*) override;
    void focusOutEvent(QFocusEvent*) override;

    QString m_description;
    std::vector<QColor> m_swatches;
    bool m_hovered { false };
};

// The versions of a theme an agent offered, as cards two to a row: pointing at one shows it on the page, moving away puts
// the page back, and clicking one keeps it. Only one offer shows at a time.
class ThemeOptionCards final : public QWidget {
public:
    struct Option {
        QString label;
        QString description;
        std::vector<QColor> swatches;
    };

    explicit ThemeOptionCards(QWidget* parent = nullptr);

    void show_options(std::vector<Option> const&);
    // Takes the cards away, and with them any preview.
    void clear();

    // The option pointed at, or nothing when the pointer left the cards.
    std::function<void(std::optional<int> index)> on_preview;
    std::function<void(int index)> on_pick;
    // The person wants none of them.
    std::function<void()> on_dismiss;

private:
    void point_at(std::optional<int> index);

    QLabel* m_title { nullptr };
    QScrollArea* m_scroll { nullptr };
    QGridLayout* m_grid { nullptr };
    QTimer* m_leave_timer { nullptr };
    std::optional<int> m_previewing;
};

}
