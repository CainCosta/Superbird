/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/InlineAutofillPopover.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordsStyle.h>
#include <UI/Qt/Theme.h>

#include <QApplication>
#include <QKeyEvent>
#include <QScreen>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

namespace Superbird::Passwords {

InlineAutofillPopover::InlineAutofillPopover(QWidget* parent)
    : QWidget(parent, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint)
{
    setAttribute(Qt::WA_ShowWithoutActivating);
    // A plain QWidget draws the background its style sheet gives it only with this, and the window would otherwise be
    // filled from the system palette.
    setAttribute(Qt::WA_StyledBackground);
    setObjectName("SuperbirdInlineAutofill");

    auto* layout = new QVBoxLayout(this);
    layout->setContentsMargins(4, 4, 4, 4);
    layout->setSpacing(0);

    m_list = new QListWidget(this);
    m_list->setFrameShape(QFrame::NoFrame);
    m_list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_list->setCursor(Qt::PointingHandCursor);
    connect(m_list, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        int row = m_list->row(item);
        if (row >= 0) {
            m_list->setCurrentRow(row);
            activate_current_row();
        }
    });
    layout->addWidget(m_list);

    update_chrome_style();
}

void InlineAutofillPopover::show_credentials(
    QPoint global_anchor_bottom_left,
    int min_width,
    std::vector<CredentialSummary> const& credentials,
    bool vaults_locked,
    bool offer_generate_password)
{
    m_list->clear();
    m_entries.clear();

    for (auto const& c : credentials) {
        QString text = QString::fromStdString(c.username.empty() ? c.name : c.username);
        if (!c.name.empty() && c.name != c.username)
            text += " — " + QString::fromStdString(c.name);
        // Saved for a sister site (live.com on outlook.com): say which, so the login isn't mistaken for this site's.
        if (!c.shared_from_site.empty())
            text += QStringLiteral(" · from ") + QString::fromStdString(c.shared_from_site);
        auto provider = QString::fromUtf8(provider_kind_name(c.provider).data());
        text += QStringLiteral(" · ") + provider;
        auto* item = new QListWidgetItem(text, m_list);
        item->setToolTip(QStringLiteral("From %1").arg(provider));
        item->setSizeHint({ 0, 32 });
        m_entries.push_back({ RowAction::Credential, c });
    }

    if (offer_generate_password) {
        auto* item = new QListWidgetItem("Suggest Strong Password…", m_list);
        item->setSizeHint({ 0, 32 });
        m_entries.push_back({ RowAction::GeneratePassword, {} });
    }

    if (vaults_locked && credentials.empty()) {
        auto* item = new QListWidgetItem("Unlock Passwords…", m_list);
        item->setSizeHint({ 0, 32 });
        m_entries.push_back({ RowAction::Unlock, {} });
    }

    if (m_entries.empty()) {
        hide();
        return;
    }

    m_list->setCurrentRow(0);
    int rows = std::min<int>(static_cast<int>(m_entries.size()), 6);
    // Fit the longest row so labels such as the vault name are not cut off, beyond a narrow field's own width.
    int text_width = 0;
    auto metrics = m_list->fontMetrics();
    for (int i = 0; i < m_list->count(); ++i)
        text_width = std::max(text_width, metrics.horizontalAdvance(m_list->item(i)->text()));
    int chrome = 40;
    if (static_cast<int>(m_entries.size()) > rows)
        chrome += m_list->style()->pixelMetric(QStyle::PM_ScrollBarExtent);
    int w = std::clamp(std::max(min_width, text_width + chrome), 260, 460);
    int h = rows * 32 + 12;
    setFixedSize(w, h);

    QPoint pos = global_anchor_bottom_left + QPoint(0, 4);
    if (auto* screen = QWidget::screen()) {
        auto avail = screen->availableGeometry();
        if (pos.x() + w > avail.right())
            pos.setX(avail.right() - w);
        if (pos.y() + h > avail.bottom())
            pos.setY(global_anchor_bottom_left.y() - h - 36);
    }

    move(pos);
    show();
    raise();
}

void InlineAutofillPopover::keyPressEvent(QKeyEvent* event)
{
    if (handle_navigation_key(event->key()))
        return;
    QWidget::keyPressEvent(event);
}

bool InlineAutofillPopover::handle_navigation_key(int key)
{
    switch (key) {
    case Qt::Key_Escape:
        hide();
        if (on_dismissed_by_user)
            on_dismissed_by_user();
        return true;
    case Qt::Key_Down:
        m_list->setCurrentRow((m_list->currentRow() + 1) % std::max(1, m_list->count()));
        return true;
    case Qt::Key_Up:
        m_list->setCurrentRow((m_list->currentRow() - 1 + m_list->count()) % std::max(1, m_list->count()));
        return true;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        activate_current_row();
        return true;
    default:
        return false;
    }
}

void InlineAutofillPopover::set_key_target(QWidget* target)
{
    m_key_target = target;
}

bool InlineAutofillPopover::is_in_key_target(QWidget const* widget) const
{
    return widget && m_key_target && (widget == m_key_target || m_key_target->isAncestorOf(widget));
}

// The dropdown is shown without taking focus, so the keys go to the page's field. While it is up, the keys that act on
// it are taken before the page sees them, or Return would submit the form instead of filling it.
void InlineAutofillPopover::showEvent(QShowEvent* event)
{
    qApp->installEventFilter(this);
    disconnect(m_focus_changed_connection);
    m_focus_changed_connection = connect(qApp, &QApplication::focusChanged, this, [this](QWidget*, QWidget* now) {
        // Focus moved out of the page, such as to the address field. A focus change into the dropdown itself, or to
        // no widget while the window deactivates, is left to the deactivation check.
        if (now && now != this && !isAncestorOf(now) && !is_in_key_target(now))
            hide();
    });
    QWidget::showEvent(event);
}

void InlineAutofillPopover::hideEvent(QHideEvent* event)
{
    qApp->removeEventFilter(this);
    disconnect(m_focus_changed_connection);
    QWidget::hideEvent(event);
}

bool InlineAutofillPopover::eventFilter(QObject* watched, QEvent* event)
{
    auto* owner_window = parentWidget() ? parentWidget()->window() : nullptr;

    switch (event->type()) {
    case QEvent::ShortcutOverride:
    case QEvent::KeyPress: {
        // Only keys meant for the page's field: Return in the address field must still navigate.
        auto* widget = qobject_cast<QWidget*>(watched);
        if (!isVisible() || !is_in_key_target(widget))
            break;
        auto* key_event = static_cast<QKeyEvent*>(event);
        if (key_event->modifiers() & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier))
            break;
        if (event->type() == QEvent::ShortcutOverride) {
            // Claim the key, so a shortcut such as Escape's doesn't take it before the key press reaches us.
            switch (key_event->key()) {
            case Qt::Key_Escape:
            case Qt::Key_Down:
            case Qt::Key_Up:
            case Qt::Key_Return:
            case Qt::Key_Enter:
                event->accept();
                return true;
            default:
                break;
            }
            break;
        }
        if (handle_navigation_key(key_event->key()))
            return true;
        break;
    }
    case QEvent::WindowDeactivate:
        // Another window came to the front, such as a private window. The dropdown floats over every window of the
        // application, so it goes away with its own window. The check waits for the activation to settle, as clicking
        // the dropdown can briefly deactivate the browser window.
        if (watched == owner_window)
            QTimer::singleShot(0, this, [this] { hide_unless_window_is_active(); });
        break;
    case QEvent::ApplicationStateChange:
        if (QGuiApplication::applicationState() != Qt::ApplicationActive)
            hide();
        break;
    default:
        break;
    }
    return QWidget::eventFilter(watched, event);
}

void InlineAutofillPopover::hide_unless_window_is_active()
{
    auto* owner_window = parentWidget() ? parentWidget()->window() : nullptr;
    auto* active = QApplication::activeWindow();
    if (active == owner_window || active == this)
        return;
    hide();
}

void InlineAutofillPopover::activate_current_row()
{
    int row = m_list->currentRow();
    if (row < 0 || static_cast<size_t>(row) >= m_entries.size())
        return;
    auto entry = m_entries[static_cast<size_t>(row)];
    hide();
    if (on_dismissed_by_user)
        on_dismissed_by_user();
    switch (entry.action) {
    case RowAction::Credential:
        if (on_pick_credential)
            on_pick_credential(entry.credential);
        break;
    case RowAction::Unlock:
        if (on_request_unlock)
            on_request_unlock();
        break;
    case RowAction::GeneratePassword:
        if (on_request_generate_password)
            on_request_generate_password();
        break;
    }
}

void InlineAutofillPopover::update_chrome_style()
{
    auto const& panel = panel_colors(*this);
    auto css = [](QColor const& color) { return Ladybird::ChromeStyle::style_sheet_color(color); };
    auto edge = Ladybird::ChromeStyle::mix(panel.surface, panel.edge, panel.edge.alphaF());

    auto style_sheet = panel_controls_style_sheet(panel)
        + QString(
            "QWidget#SuperbirdInlineAutofill { background: %1; border: 1px solid %2; border-radius: 8px; }"
            "QListWidget { background: transparent; color: %3; outline: 0; border: 0; }"
            "QListWidget::item { padding: 4px 8px; border-radius: 6px; }"
            "QListWidget::item:selected, QListWidget::item:hover { background: %4; color: white; }")
              .arg(css(panel.surface), css(edge), css(panel.text), css(Ladybird::Theme::selected_row()));
    apply_panel_style(*this, style_sheet);
}

}
