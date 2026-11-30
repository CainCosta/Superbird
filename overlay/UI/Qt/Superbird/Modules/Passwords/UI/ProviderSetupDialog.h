/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenProtocol.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>

#include <AK/Optional.h>
#include <AK/RefPtr.h>
#include <LibWebView/Forward.h>
#include <QDialog>

#include <functional>
#include <optional>
#include <string>
#include <utility>

class QCheckBox;
class QComboBox;
class QFormLayout;
class QLabel;
class QLineEdit;
class QPushButton;
class QTabWidget;
class QWidget;

namespace Superbird::Passwords {

class ProviderSetupDialog final : public QDialog {
    Q_OBJECT

public:
    explicit ProviderSetupDialog(QWidget* parent = nullptr, ProviderKind initial_tab = ProviderKind::Bitwarden);

    virtual ~ProviderSetupDialog() override;

    void update_chrome_style();

    // Opens a page for the user (Duo's prompt) somewhere they can reach while this dialog is up.
    std::function<void(QString const&)> on_open_url;

protected:
    virtual bool event(QEvent*) override;

private:
    QWidget* build_bitwarden_tab();
    QWidget* build_local_vault_tab();
    QWidget* build_onepassword_tab();
    void refresh_status_labels();
    void submit_bitwarden(std::optional<int> two_factor_provider, std::optional<std::string> two_factor_token);
    void show_bitwarden_challenge(BitwardenTwoFactorChallenge const&, std::string const& error);
    void update_bitwarden_2fa_method(bool send_email_now);
    void send_bitwarden_email_code();
    void open_bitwarden_duo();
    void forget_last_two_factor();
    void start_bitwarden_security_key(bool use_app_id, std::string pin, Optional<u64> pin_device_id);

    QTabWidget* m_tabs { nullptr };
    bool m_is_updating_chrome_style { false };

    // Bitwarden tab widgets
    QComboBox* m_bw_region { nullptr };
    QLineEdit* m_bw_custom_url { nullptr };
    QComboBox* m_bw_auth_mode { nullptr };
    QLineEdit* m_bw_email { nullptr };
    QLineEdit* m_bw_password { nullptr };
    QLineEdit* m_bw_client_id { nullptr };
    QLineEdit* m_bw_client_secret { nullptr };
    QWidget* m_bw_api_row { nullptr };
    QWidget* m_bw_2fa_row { nullptr };
    QComboBox* m_bw_2fa_provider { nullptr };
    QLineEdit* m_bw_2fa_code { nullptr };
    QFormLayout* m_bw_2fa_form { nullptr };
    QLabel* m_bw_2fa_hint { nullptr };
    QPushButton* m_bw_2fa_send_btn { nullptr };
    QPushButton* m_bw_duo_btn { nullptr };
    QCheckBox* m_bw_remember { nullptr };
    QPushButton* m_bw_nd_resend_btn { nullptr };
    QPushButton* m_bw_key_btn { nullptr };
    QString m_bw_duo_auth_url;
    // The second factor that got past two-step login, for a new-device check that follows it.
    std::optional<std::pair<int, std::string>> m_bw_last_2fa;
    std::string m_bw_webauthn_options;
    RefPtr<WebView::SecurityKeySession> m_security_key_session;
    QWidget* m_bw_new_device_row { nullptr };
    QLineEdit* m_bw_new_device_otp { nullptr };
    QCheckBox* m_bw_biometric { nullptr };
    QLabel* m_bw_status { nullptr };
    QPushButton* m_bw_signin_btn { nullptr };
    QPushButton* m_bw_signout_btn { nullptr };

    // Local Vault tab widgets
    QLineEdit* m_lv_passphrase { nullptr };
    QLineEdit* m_lv_confirm { nullptr };
    QCheckBox* m_lv_biometric { nullptr };
    QLabel* m_lv_status { nullptr };
    QPushButton* m_lv_setup_btn { nullptr };
    QPushButton* m_lv_import_btn { nullptr };
    QPushButton* m_lv_export_btn { nullptr };
    QPushButton* m_lv_reset_btn { nullptr };
    bool m_lv_was_configured { false };

    // 1Password tab widgets
    QLabel* m_op_status { nullptr };
    QPushButton* m_op_connect_btn { nullptr };
};

}
