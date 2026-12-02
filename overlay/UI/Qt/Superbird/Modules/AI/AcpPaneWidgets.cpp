/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPaneWidgets.h>
#include <UI/Qt/Superbird/Modules/AI/OrbWidget.h>
#include <UI/Qt/Theme.h>

#include <QAbstractTextDocumentLayout>
#include <QEvent>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QRadialGradient>
#include <QScrollArea>
#include <QTextBlock>
#include <QApplication>
#include <QVBoxLayout>

#include <algorithm>

namespace Superbird {

// MARK: FlowLayout

FlowLayout::FlowLayout(QWidget* parent, int spacing)
    : QLayout(parent)
    , m_gap(spacing)
{
    setContentsMargins(0, 0, 0, 0);
}

FlowLayout::~FlowLayout()
{
    for (auto* item : m_items)
        delete item;
}

void FlowLayout::addItem(QLayoutItem* item)
{
    m_items.push_back(item);
}

QLayoutItem* FlowLayout::itemAt(int index) const
{
    if (index < 0 || index >= count())
        return nullptr;
    return m_items[static_cast<size_t>(index)];
}

QLayoutItem* FlowLayout::takeAt(int index)
{
    if (index < 0 || index >= count())
        return nullptr;
    auto* item = m_items[static_cast<size_t>(index)];
    m_items.erase(m_items.begin() + index);
    return item;
}

QSize FlowLayout::minimumSize() const
{
    QSize size;
    for (auto* item : m_items)
        size = size.expandedTo(item->minimumSize());
    auto margins = contentsMargins();
    return size + QSize(margins.left() + margins.right(), margins.top() + margins.bottom());
}

void FlowLayout::setGeometry(QRect const& rect)
{
    QLayout::setGeometry(rect);
    arrange(rect, true);
}

int FlowLayout::arrange(QRect const& rect, bool apply) const
{
    auto margins = contentsMargins();
    auto area = rect.adjusted(margins.left(), margins.top(), -margins.right(), -margins.bottom());
    int x = area.x();
    int y = area.y();
    int row_height = 0;
    for (auto* item : m_items) {
        if (item->isEmpty())
            continue;
        auto size = item->sizeHint().boundedTo(QSize(area.width(), QWIDGETSIZE_MAX));
        if (x > area.x() && x + size.width() > area.right() + 1) {
            x = area.x();
            y += row_height + m_gap;
            row_height = 0;
        }
        if (apply)
            item->setGeometry(QRect(QPoint(x, y), size));
        x += size.width() + m_gap;
        row_height = std::max(row_height, size.height());
    }
    return y + row_height - rect.y() + margins.bottom();
}

// MARK: OrbStage

OrbStage::OrbStage(QWidget* parent)
    : QWidget(parent)
{
    m_orb = new OrbWidget(ORB_SIZE, this);
    setMinimumHeight(ORB_SIZE);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
    // NB: Only the orb is named, as the glow behind it says nothing.
    m_orb->setAccessibleName("AI status");
}

void OrbStage::set_glow(QColor color)
{
    m_glow = color;
    update();
}

void OrbStage::resizeEvent(QResizeEvent*)
{
    m_orb->move((width() - ORB_SIZE) / 2, (height() - ORB_SIZE) / 2);
}

void OrbStage::paintEvent(QPaintEvent*)
{
    if (!m_glow.isValid())
        return;
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto center = QPointF(width() / 2.0, height() / 2.0);
    // As the design's glow: the accent at its center, gone by seven tenths of the way out.
    qreal radius = ORB_SIZE * 0.625;
    QRadialGradient gradient(center, radius);
    auto clear = m_glow;
    clear.setAlpha(0);
    gradient.setColorAt(0, m_glow);
    gradient.setColorAt(0.7, clear);
    gradient.setColorAt(1, clear);
    painter.setPen(Qt::NoPen);
    painter.setBrush(gradient);
    painter.drawEllipse(center, radius, radius);
}

// MARK: InputBox

InputBox::InputBox(std::function<void()> send)
    : m_send(std::move(send))
{
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setTabChangesFocus(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QObject::connect(this, &QPlainTextEdit::textChanged, this, [this] { fit_height(); });
    QObject::connect(document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this, [this] { fit_height(); });
}

void InputBox::fit_height()
{
    constexpr int MAX_LINES = 5;
    int lines = 0;
    for (auto block = document()->begin(); block.isValid(); block = block.next())
        lines += std::max(1, block.lineCount());
    auto shown = std::clamp(lines, 1, MAX_LINES);
    auto margins = contentsMargins();
    auto height = shown * fontMetrics().lineSpacing() + static_cast<int>(2 * document()->documentMargin()) + margins.top() + margins.bottom();
    setVerticalScrollBarPolicy(lines > MAX_LINES ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    if (this->height() != height || minimumHeight() != height)
        setFixedHeight(height);
}

void InputBox::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && !(event->modifiers() & Qt::ShiftModifier)) {
        m_send();
        return;
    }
    QPlainTextEdit::keyPressEvent(event);
}

void InputBox::resizeEvent(QResizeEvent* event)
{
    QPlainTextEdit::resizeEvent(event);
    // NB: A narrower box wraps the text onto more lines.
    fit_height();
}

void InputBox::changeEvent(QEvent* event)
{
    QPlainTextEdit::changeEvent(event);
    // NB: The style sheet sets the box's font once it is polished, which changes the height of a line.
    if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange)
        fit_height();
}

// MARK: SendButton

SendButton::SendButton(QWidget* parent)
    : QAbstractButton(parent)
{
    setFixedSize(sizeHint());
    setCursor(Qt::PointingHandCursor);
    setFocusPolicy(Qt::NoFocus);
    set_mode(Mode::Send);
}

void SendButton::set_mode(Mode mode)
{
    m_mode = mode;
    auto name = mode == Mode::Send ? QStringLiteral("Send") : mode == Mode::Stop ? QStringLiteral("Stop") : QStringLiteral("Cancel");
    setAccessibleName(name);
    setToolTip(name);
    update();
}

void SendButton::enterEvent(QEnterEvent* event)
{
    m_hovered = true;
    update();
    QAbstractButton::enterEvent(event);
}

void SendButton::leaveEvent(QEvent* event)
{
    m_hovered = false;
    update();
    QAbstractButton::leaveEvent(event);
}

void SendButton::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto fill = Ladybird::Theme::accent_fill();
    if (isDown())
        fill = Ladybird::ChromeStyle::mix(fill, Qt::black, 0.18);
    else if (m_hovered)
        fill = Ladybird::ChromeStyle::mix(fill, Qt::black, 0.08);
    painter.setPen(Qt::NoPen);
    painter.setBrush(fill);
    painter.drawRoundedRect(QRectF(rect()), 7, 7);

    // The glyph, drawn on a 24-point grid in the middle of the button.
    painter.translate(width() / 2.0, height() / 2.0);
    painter.scale(15.0 / 24, 15.0 / 24);
    painter.translate(-12, -12);
    switch (m_mode) {
    case Mode::Send: {
        painter.setPen(QPen(Qt::white, 2.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);
        QPainterPath arrow;
        arrow.moveTo(12, 19);
        arrow.lineTo(12, 5);
        arrow.moveTo(6, 11);
        arrow.lineTo(12, 5);
        arrow.lineTo(18, 11);
        painter.drawPath(arrow);
        break;
    }
    case Mode::Stop:
        painter.setPen(Qt::NoPen);
        painter.setBrush(Qt::white);
        painter.drawRoundedRect(QRectF(6, 6, 12, 12), 2.5, 2.5);
        break;
    case Mode::Cancel:
        painter.setPen(QPen(Qt::white, 2.4, Qt::SolidLine, Qt::RoundCap));
        painter.drawLine(QPointF(7, 7), QPointF(17, 17));
        painter.drawLine(QPointF(17, 7), QPointF(7, 17));
        break;
    }
}

// MARK: ComposeBox

ComposeBox::ComposeBox(InputBox& input, SendButton& button, QWidget* parent)
    : QFrame(parent)
    , m_input(input)
{
    setObjectName("SuperbirdAiCompose");
    auto* layout = new QHBoxLayout(this);
    layout->setContentsMargins(RING + 8, RING + 4, RING + 4, RING + 4);
    layout->setSpacing(8);
    layout->addWidget(&input, 1, Qt::AlignVCenter);
    layout->addWidget(&button, 0, Qt::AlignBottom);
    input.installEventFilter(this);
    setCursor(Qt::IBeamCursor);
    button.setCursor(Qt::PointingHandCursor);
}

bool ComposeBox::eventFilter(QObject* watched, QEvent* event)
{
    if (watched == &m_input && (event->type() == QEvent::FocusIn || event->type() == QEvent::FocusOut))
        update();
    return QFrame::eventFilter(watched, event);
}

void ComposeBox::mousePressEvent(QMouseEvent* event)
{
    // NB: A click anywhere in the field, around the text too, goes to the message box.
    m_input.setFocus(Qt::MouseFocusReason);
    QFrame::mousePressEvent(event);
}

void ComposeBox::paintEvent(QPaintEvent*)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    auto const& chrome = Ladybird::Theme::chrome(*this);
    auto focused = m_input.hasFocus();
    auto box = QRectF(rect()).adjusted(RING, RING, -RING, -RING);
    constexpr qreal radius = 10;
    if (focused) {
        painter.setPen(QPen(Ladybird::Theme::focus_ring(), RING));
        painter.setBrush(Qt::NoBrush);
        auto halo = box.adjusted(-RING / 2.0, -RING / 2.0, RING / 2.0, RING / 2.0);
        painter.drawRoundedRect(halo, radius + RING / 2.0, radius + RING / 2.0);
    }
    painter.setPen(Qt::NoPen);
    painter.setBrush(focused ? chrome.field_focused : chrome.field);
    painter.drawRoundedRect(box, radius, radius);
    auto edge = focused ? Ladybird::Theme::focus_edge() : chrome.field_edge;
    if (edge.alpha() > 0) {
        painter.setPen(QPen(edge, 1));
        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), radius - 0.5, radius - 0.5);
    }
}

// MARK: EarlierList

EarlierList::EarlierList(QWidget& parent, QWidget& anchor)
    : QWidget(&parent)
    , m_anchor(anchor)
{
    hide();
    setAccessibleName("Earlier in this conversation");
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    m_card = new QFrame(this);
    m_card->setObjectName("SuperbirdAiEarlierCard");
    outer->addWidget(m_card);
    auto* card_layout = new QVBoxLayout(m_card);
    card_layout->setContentsMargins(5, 5, 5, 5);
    auto* scroll = new QScrollArea(m_card);
    scroll->setObjectName("SuperbirdAiEarlierScroll");
    // NB: A click on a row would otherwise give the focus to the scroll area, which loses it as the list closes.
    scroll->setFocusPolicy(Qt::NoFocus);
    scroll->setFrameShape(QFrame::NoFrame);
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_rows = new QWidget;
    m_rows->setObjectName("SuperbirdAiEarlierRows");
    m_rows_layout = new QVBoxLayout(m_rows);
    m_rows_layout->setContentsMargins(0, 0, 0, 0);
    m_rows_layout->setSpacing(0);
    scroll->setWidget(m_rows);
    card_layout->addWidget(scroll);
}

void EarlierList::show_rows(std::vector<Row> const& rows, QPoint position, int width)
{
    constexpr int ROW_HEIGHT = 48;
    constexpr int MAX_SHOWN = 7;
    while (auto* item = m_rows_layout->takeAt(0)) {
        // NB: Later, as the click on a row may be what is closing the list.
        if (auto* widget = item->widget()) {
            widget->hide();
            widget->deleteLater();
        }
        delete item;
    }
    ensurePolished();
    auto text_width = width - 10 - 20;
    for (size_t index = 0; index < rows.size(); ++index) {
        auto* row = new QPushButton(m_rows);
        row->setObjectName("SuperbirdAiEarlierRow");
        row->setCursor(Qt::PointingHandCursor);
        row->setFixedHeight(ROW_HEIGHT);
        // NB: The list closes on a click, and a row that kept the focus would hand it to the window's first control.
        row->setFocusPolicy(Qt::NoFocus);
        row->setAccessibleName(rows[index].question);
        auto* text = new QVBoxLayout(row);
        text->setContentsMargins(10, 6, 10, 6);
        text->setSpacing(1);
        auto* question = new QLabel(row);
        question->setObjectName("SuperbirdAiEarlierQuestion");
        question->setTextFormat(Qt::PlainText);
        question->setAttribute(Qt::WA_TransparentForMouseEvents);
        auto* preview = new QLabel(row);
        preview->setObjectName("SuperbirdAiEarlierPreview");
        preview->setTextFormat(Qt::PlainText);
        preview->setAttribute(Qt::WA_TransparentForMouseEvents);
        text->addWidget(question);
        text->addWidget(preview);
        question->ensurePolished();
        preview->ensurePolished();
        auto one_line = [](QString text) { return text.simplified(); };
        question->setText(question->fontMetrics().elidedText(one_line(rows[index].question), Qt::ElideRight, text_width));
        preview->setText(preview->fontMetrics().elidedText(one_line(rows[index].preview), Qt::ElideRight, text_width));
        auto picked = static_cast<int>(index);
        QObject::connect(row, &QPushButton::clicked, this, [this, picked] {
            close();
            if (on_pick)
                on_pick(picked);
        });
        m_rows_layout->addWidget(row);
    }
    auto shown = std::min(static_cast<int>(rows.size()), MAX_SHOWN);
    setGeometry(QRect(position, QSize(width, shown * ROW_HEIGHT + 12)));
    show();
    raise();
}

void EarlierList::showEvent(QShowEvent* event)
{
    QWidget::showEvent(event);
    qApp->installEventFilter(this);
}

void EarlierList::hideEvent(QHideEvent* event)
{
    qApp->removeEventFilter(this);
    QWidget::hideEvent(event);
}

bool EarlierList::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonPress) {
        // A click anywhere else closes the list, and still does what it does there.
        auto* target = qobject_cast<QWidget*>(watched);
        auto inside = [&](QWidget& widget) { return target == &widget || widget.isAncestorOf(target); };
        if (target && !inside(*this) && !inside(m_anchor))
            hide();
    } else if (event->type() == QEvent::KeyPress && static_cast<QKeyEvent*>(event)->key() == Qt::Key_Escape
        && qobject_cast<QWidget*>(watched) && static_cast<QWidget*>(watched)->window() == window()) {
        hide();
        return true;
    } else if (event->type() == QEvent::WindowDeactivate && watched == window()) {
        hide();
    }
    return QWidget::eventFilter(watched, event);
}

}
