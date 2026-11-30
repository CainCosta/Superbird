/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>

#include <QListWidget>
#include <QPointer>
#include <QWidget>

#include <functional>
#include <vector>

namespace Superbird::Passwords {

// Lightweight inline autofill dropdown anchored directly below a focused login/password/OTP field.
class InlineAutofillPopover final : public QWidget {
    Q_OBJECT

public:
    explicit InlineAutofillPopover(QWidget* parent = nullptr);

    void show_credentials(
        QPoint global_anchor_bottom_left,
        int min_width,
        std::vector<CredentialSummary> const& credentials,
        bool vaults_locked,
        bool offer_generate_password);

    void update_chrome_style();

    // The page view whose focused field the dropdown belongs to. Only keys sent to it act on the dropdown, and the
    // dropdown hides when focus leaves it, such as for the address field.
    void set_key_target(QWidget*);

    std::function<void(CredentialSummary const&)> on_pick_credential;
    std::function<void()> on_request_unlock;
    std::function<void()> on_request_generate_password;
    // Escape, or a row was picked: the dropdown shouldn't come back for the same field.
    std::function<void()> on_dismissed_by_user;

protected:
    virtual void keyPressEvent(QKeyEvent*) override;
    virtual void showEvent(QShowEvent*) override;
    virtual void hideEvent(QHideEvent*) override;
    virtual bool eventFilter(QObject*, QEvent*) override;

private:
    enum class RowAction : uint8_t {
        Credential,
        Unlock,
        GeneratePassword,
    };
    struct RowEntry {
        RowAction action { RowAction::Credential };
        CredentialSummary credential;
    };

    void activate_current_row();
    // Up, Down, Return, Enter and Escape act on the dropdown. Returns whether the key was handled.
    bool handle_navigation_key(int key);
    void hide_unless_window_is_active();

    bool is_in_key_target(QWidget const*) const;

    QListWidget* m_list { nullptr };
    QPointer<QWidget> m_key_target;
    QMetaObject::Connection m_focus_changed_connection;
    std::vector<RowEntry> m_entries;
};

}
