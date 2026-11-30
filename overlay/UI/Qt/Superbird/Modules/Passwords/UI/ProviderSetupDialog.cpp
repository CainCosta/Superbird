/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/SecurityKey.h>
#include <UI/Qt/ChromeStyle.h>
#include <UI/Qt/Superbird/Modules/Passwords/Keyring/Keyring.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasswordManagerService.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordsStyle.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/ProviderSetupDialog.h>
#include <UI/Qt/Theme.h>

#include <QCheckBox>
#include <QComboBox>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPointer>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QVBoxLayout>

namespace Superbird::Passwords {

namespace {

QString login_count_text(size_t count)
{
    if (count == 1)
        return QStringLiteral("1 login");
    return QStringLiteral("%1 logins").arg(count);
}

}

ProviderSetupDialog::ProviderSetupDialog(QWidget* parent, ProviderKind initial_tab)
    : QDialog(parent)
{
    setObjectName("SuperbirdProviderSetupDialog");
    setWindowTitle("Superbird Password Providers");
    setMinimumWidth(460);
    setModal(true);

    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(16, 16, 16, 16);
    root->setSpacing(12);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(build_bitwarden_tab(), "Bitwarden / Vaultwarden");
    m_tabs->addTab(build_local_vault_tab(), "Local Vault");
    m_tabs->addTab(build_onepassword_tab(), "1Password");

    if (initial_tab == ProviderKind::LocalVault)
        m_tabs->setCurrentIndex(1);
    else if (initial_tab == ProviderKind::OnePassword)
        m_tabs->setCurrentIndex(2);
    else
        m_tabs->setCurrentIndex(0);

    root->addWidget(m_tabs);

    auto* footer = new QHBoxLayout;
    footer->addStretch(1);
    auto* close_btn = new QPushButton("Close", this);
    connect(close_btn, &QPushButton::clicked, this, &QDialog::accept);
    footer->addWidget(close_btn);
    root->addLayout(footer);

    update_chrome_style();
    refresh_status_labels();
}

bool ProviderSetupDialog::event(QEvent* event)
{
    switch (event->type()) {
    case QEvent::PaletteChange:
    case QEvent::ApplicationPaletteChange:
    case QEvent::ThemeChange:
        update_chrome_style();
        break;
    default:
        break;
    }
    return QDialog::event(event);
}

void ProviderSetupDialog::update_chrome_style()
{
    // Restyling changes the palette, which would bring us back here.
    if (m_is_updating_chrome_style)
        return;
    m_is_updating_chrome_style = true;

    auto const& panel = panel_colors(*this);
    constexpr auto scope = "QDialog#SuperbirdProviderSetupDialog";
    // The warnings this dialog asks are message boxes inside it, so they take its colors too.
    auto style_sheet = QString("%1 { color: %2; background: %3; } %1 QMessageBox { background: %3; }")
                           .arg(scope, Ladybird::ChromeStyle::style_sheet_color(panel.text), Ladybird::ChromeStyle::style_sheet_color(panel.surface))
        + panel_controls_style_sheet(panel, scope);
    apply_panel_style(*this, style_sheet);

    m_is_updating_chrome_style = false;
}

ProviderSetupDialog::~ProviderSetupDialog()
{
    // Nobody is left to finish a Duo sign-in, or any other half-done sign-in, this dialog started.
    PasswordManagerService::the().cancel_duo_wait();
    PasswordManagerService::the().bitwarden().cancel_pending_login();
    forget_last_two_factor();
    if (m_security_key_session)
        m_security_key_session->cancel();
}

QWidget* ProviderSetupDialog::build_bitwarden_tab()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto* form = new QFormLayout;
    form->setSpacing(8);

    m_bw_region = new QComboBox(page);
    m_bw_region->addItem("Bitwarden Cloud (US)", static_cast<int>(BitwardenRegion::US));
    m_bw_region->addItem("Bitwarden Cloud (EU)", static_cast<int>(BitwardenRegion::EU));
    m_bw_region->addItem("Self-Hosted / Vaultwarden", static_cast<int>(BitwardenRegion::Custom));
    form->addRow("Server", m_bw_region);

    m_bw_custom_url = new QLineEdit(page);
    m_bw_custom_url->setPlaceholderText("https://vault.example.com");
    form->addRow("Server URL", m_bw_custom_url);
    // Hide the whole row, so its label doesn't stay behind without a field.
    form->setRowVisible(m_bw_custom_url, false);

    connect(m_bw_region, qOverload<int>(&QComboBox::currentIndexChanged), this, [form, this](int idx) {
        form->setRowVisible(m_bw_custom_url, idx == 2);
    });

    m_bw_auth_mode = new QComboBox(page);
    m_bw_auth_mode->addItem("Email & Master Password", 0);
    m_bw_auth_mode->addItem("API Key + Master Password", 1);
    form->addRow("Sign-in method", m_bw_auth_mode);

    m_bw_email = new QLineEdit(page);
    m_bw_email->setPlaceholderText("you@example.com");
    form->addRow("Email", m_bw_email);

    m_bw_password = new QLineEdit(page);
    m_bw_password->setEchoMode(QLineEdit::Password);
    m_bw_password->setPlaceholderText("Master Password");
    form->addRow("Master Password", m_bw_password);

    layout->addLayout(form);

    m_bw_api_row = new QWidget(page);
    auto* api_form = new QFormLayout(m_bw_api_row);
    api_form->setContentsMargins(0, 0, 0, 0);
    m_bw_client_id = new QLineEdit(m_bw_api_row);
    m_bw_client_id->setPlaceholderText("user.xxxxxxxx-xxxx-...");
    m_bw_client_secret = new QLineEdit(m_bw_api_row);
    m_bw_client_secret->setEchoMode(QLineEdit::Password);
    api_form->addRow("Client ID", m_bw_client_id);
    api_form->addRow("Client Secret", m_bw_client_secret);
    m_bw_api_row->setVisible(false);
    layout->addWidget(m_bw_api_row);

    connect(m_bw_auth_mode, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        m_bw_api_row->setVisible(idx == 1);
    });

    m_bw_2fa_row = new QWidget(page);
    auto* tfa_layout = new QVBoxLayout(m_bw_2fa_row);
    tfa_layout->setContentsMargins(0, 0, 0, 0);
    tfa_layout->setSpacing(6);
    auto* tfa_form = new QFormLayout;
    m_bw_2fa_form = tfa_form;
    tfa_form->setContentsMargins(0, 0, 0, 0);
    // Filled from the server's challenge with the methods this account has turned on.
    m_bw_2fa_provider = new QComboBox(m_bw_2fa_row);
    tfa_form->addRow("Two-step login", m_bw_2fa_provider);
    m_bw_2fa_code = new QLineEdit(m_bw_2fa_row);
    m_bw_2fa_code->setPlaceholderText("6-digit code");
    tfa_form->addRow("Code", m_bw_2fa_code);
    tfa_layout->addLayout(tfa_form);
    m_bw_2fa_hint = new QLabel(m_bw_2fa_row);
    m_bw_2fa_hint->setWordWrap(true);
    tfa_layout->addWidget(m_bw_2fa_hint);
    auto* tfa_buttons = new QHBoxLayout;
    m_bw_2fa_send_btn = new QPushButton("Email Me a Code", m_bw_2fa_row);
    m_bw_duo_btn = new QPushButton("Open Duo…", m_bw_2fa_row);
    m_bw_key_btn = new QPushButton("Use Security Key", m_bw_2fa_row);
    tfa_buttons->addWidget(m_bw_2fa_send_btn);
    tfa_buttons->addWidget(m_bw_duo_btn);
    tfa_buttons->addWidget(m_bw_key_btn);
    tfa_buttons->addStretch(1);
    tfa_layout->addLayout(tfa_buttons);
    m_bw_remember = new QCheckBox("Remember this device (skip two-step login here for 30 days)", m_bw_2fa_row);
    m_bw_remember->setChecked(true);
    tfa_layout->addWidget(m_bw_remember);
    m_bw_2fa_row->setVisible(false);
    layout->addWidget(m_bw_2fa_row);

    connect(m_bw_2fa_provider, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        update_bitwarden_2fa_method(true);
    });
    connect(m_bw_2fa_send_btn, &QPushButton::clicked, this, [this] {
        send_bitwarden_email_code();
    });
    connect(m_bw_duo_btn, &QPushButton::clicked, this, [this] {
        open_bitwarden_duo();
    });
    connect(m_bw_key_btn, &QPushButton::clicked, this, [this] {
        start_bitwarden_security_key(false, {}, {});
    });

    m_bw_new_device_row = new QWidget(page);
    auto* nd_layout = new QVBoxLayout(m_bw_new_device_row);
    nd_layout->setContentsMargins(0, 0, 0, 0);
    nd_layout->setSpacing(6);
    auto* nd_form = new QFormLayout;
    nd_form->setContentsMargins(0, 0, 0, 0);
    m_bw_new_device_otp = new QLineEdit(m_bw_new_device_row);
    m_bw_new_device_otp->setPlaceholderText("Code from Bitwarden's email");
    nd_form->addRow("Device code", m_bw_new_device_otp);
    nd_layout->addLayout(nd_form);
    auto* nd_buttons = new QHBoxLayout;
    m_bw_nd_resend_btn = new QPushButton("Send a New Code", m_bw_new_device_row);
    nd_buttons->addWidget(m_bw_nd_resend_btn);
    nd_buttons->addStretch(1);
    nd_layout->addLayout(nd_buttons);
    m_bw_new_device_row->setVisible(false);
    layout->addWidget(m_bw_new_device_row);

    connect(m_bw_nd_resend_btn, &QPushButton::clicked, this, [this] {
        m_bw_nd_resend_btn->setEnabled(false);
        m_bw_status->setText("Asking Bitwarden for a new code…");
        PasswordManagerService::the().bitwarden().resend_new_device_code([this, guard = QPointer(this)](bool ok, std::string err) {
            if (!guard)
                return;
            m_bw_nd_resend_btn->setEnabled(true);
            m_bw_status->setText(ok ? "Bitwarden sent a new code. Check your email." : QString::fromStdString(err));
        });
    });

    // Changing who signs in drops a half-finished two-step sign-in.
    auto reset_challenge = [this] {
        if (!m_bw_2fa_row->isVisible() && !m_bw_new_device_row->isVisible())
            return;
        PasswordManagerService::the().bitwarden().cancel_pending_login();
        PasswordManagerService::the().cancel_duo_wait();
        forget_last_two_factor();
        m_bw_2fa_code->clear();
        m_bw_new_device_otp->clear();
        m_bw_2fa_row->setVisible(false);
        m_bw_new_device_row->setVisible(false);
        m_bw_status->clear();
    };
    connect(m_bw_email, &QLineEdit::textEdited, this, reset_challenge);
    connect(m_bw_region, qOverload<int>(&QComboBox::currentIndexChanged), this, reset_challenge);

    m_bw_biometric = new QCheckBox("Enable Touch ID / OS Keyring unlock", page);
    // Opt-in: keeping the vault key in the OS keyring trades the master password for a login session.
    m_bw_biometric->setChecked(false);
    m_bw_biometric->setEnabled(Keyring::is_available());
    layout->addWidget(m_bw_biometric);

    m_bw_status = new QLabel(page);
    m_bw_status->setWordWrap(true);
    layout->addWidget(m_bw_status);

    auto* buttons = new QHBoxLayout;
    m_bw_signin_btn = new QPushButton("Sign In && Sync", page);
    m_bw_signout_btn = new QPushButton("Sign Out", page);
    buttons->addWidget(m_bw_signin_btn);
    buttons->addWidget(m_bw_signout_btn);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    auto& bw = PasswordManagerService::the().bitwarden();
    if (bw.is_configured()) {
        m_bw_region->setCurrentIndex(static_cast<int>(bw.region()));
        m_bw_custom_url->setText(QString::fromStdString(bw.custom_server_url()));
        m_bw_email->setText(QString::fromStdString(bw.email()));
        // Show the account's current choice; signing in again keeps or changes it.
        m_bw_biometric->setChecked(bw.biometric_unlock_enabled());
    }

    connect(m_bw_signin_btn, &QPushButton::clicked, this, [this] {
        std::optional<int> tfa_prov;
        std::optional<std::string> tfa_code;
        if (m_bw_2fa_row->isVisible() && m_bw_2fa_code->isVisible() && !m_bw_2fa_code->text().trimmed().isEmpty()) {
            tfa_prov = m_bw_2fa_provider->currentData().toInt();
            // Authenticator and email codes are digits; people paste them with spaces.
            auto code = m_bw_2fa_code->text().trimmed();
            if (*tfa_prov != static_cast<int>(BitwardenTwoFactorProvider::YubiKey))
                code.remove(QLatin1Char(' '));
            tfa_code = code.toStdString();
        } else if (m_bw_new_device_row->isVisible() && m_bw_last_2fa) {
            // A new-device check after two-step login wants that code again alongside the device code.
            tfa_prov = m_bw_last_2fa->first;
            tfa_code = m_bw_last_2fa->second;
        }
        submit_bitwarden(tfa_prov, std::move(tfa_code));
    });
    connect(m_bw_2fa_code, &QLineEdit::returnPressed, m_bw_signin_btn, &QPushButton::click);
    connect(m_bw_new_device_otp, &QLineEdit::returnPressed, m_bw_signin_btn, &QPushButton::click);
    connect(m_bw_password, &QLineEdit::returnPressed, m_bw_signin_btn, &QPushButton::click);

    connect(m_bw_signout_btn, &QPushButton::clicked, this, [this] {
        PasswordManagerService::the().cancel_duo_wait();
        m_bw_2fa_row->setVisible(false);
        m_bw_new_device_row->setVisible(false);
        PasswordManagerService::the().bitwarden().sign_out();
        m_bw_status->setText("Signed out of Bitwarden and cleared offline cache.");
        refresh_status_labels();
    });

    return page;
}

void ProviderSetupDialog::submit_bitwarden(std::optional<int> two_factor_provider, std::optional<std::string> two_factor_token)
{
    auto& bw = PasswordManagerService::the().bitwarden();
    auto region = static_cast<BitwardenRegion>(m_bw_region->currentData().toInt());
    auto custom_url = m_bw_custom_url->text().trimmed().toStdString();
    auto email = m_bw_email->text().trimmed().toStdString();
    auto pw = m_bw_password->text().toStdString();
    bool bio = m_bw_biometric->isChecked();
    bool remember = m_bw_remember->isChecked();

    m_bw_signin_btn->setEnabled(false);
    m_bw_status->setText(two_factor_token ? "Checking the code…" : "Signing in and syncing vault…");
    if (two_factor_provider && two_factor_token)
        m_bw_last_2fa = std::make_pair(*two_factor_provider, *two_factor_token);

    auto handle_result = [this, guard = QPointer(this)](BitwardenLoginResult result) {
        if (!guard)
            return;
        m_bw_signin_btn->setEnabled(true);
        if (result.ok) {
            forget_last_two_factor();
            m_bw_password->clear();
            m_bw_2fa_code->clear();
            m_bw_new_device_otp->clear();
            m_bw_2fa_row->setVisible(false);
            m_bw_new_device_row->setVisible(false);
            m_bw_status->setText("Signed in and vault synced.");
            refresh_status_labels();
            return;
        }
        if (result.challenge.has_value()) {
            show_bitwarden_challenge(*result.challenge, result.error);
            return;
        }
        m_bw_status->setText(QString::fromStdString(result.error));
    };

    if (m_bw_auth_mode->currentData().toInt() == 1) {
        bw.login_with_api_key(
            region,
            custom_url,
            email,
            m_bw_client_id->text().trimmed().toStdString(),
            m_bw_client_secret->text().trimmed().toStdString(),
            pw,
            bio,
            std::move(handle_result));
    } else {
        std::optional<std::string> nd_code;
        if (m_bw_new_device_row->isVisible() && !m_bw_new_device_otp->text().trimmed().isEmpty())
            nd_code = m_bw_new_device_otp->text().remove(QLatin1Char(' ')).trimmed().toStdString();

        bw.login_with_password(
            region,
            custom_url,
            email,
            pw,
            two_factor_token ? two_factor_provider : std::nullopt,
            two_factor_token ? std::optional<std::string_view>(*two_factor_token) : std::nullopt,
            nd_code ? std::optional<std::string_view>(*nd_code) : std::nullopt,
            bio,
            remember,
            std::move(handle_result));
    }
    cleanse_string(pw);
    if (two_factor_token)
        cleanse_string(*two_factor_token);
}

void ProviderSetupDialog::show_bitwarden_challenge(BitwardenTwoFactorChallenge const& challenge, std::string const& error)
{
    if (challenge.is_new_device_verification) {
        m_bw_2fa_row->setVisible(false);
        m_bw_new_device_row->setVisible(true);
        m_bw_new_device_otp->clear();
        m_bw_new_device_otp->setFocus();
        m_bw_status->setText(QString::fromStdString(challenge.message));
        return;
    }

    bool fresh = !m_bw_2fa_row->isVisible();
    m_bw_new_device_row->setVisible(false);
    m_bw_2fa_row->setVisible(true);

    // Offer the methods the account has, strongest first, keeping the current pick on a retry.
    int previous = m_bw_2fa_provider->currentData().isValid() ? m_bw_2fa_provider->currentData().toInt() : -1;
    {
        QSignalBlocker blocker(m_bw_2fa_provider);
        m_bw_2fa_provider->clear();
        using P = BitwardenTwoFactorProvider;
        auto add = [&](P p, QString const& label) {
            if (challenge.has_provider(p))
                m_bw_2fa_provider->addItem(label, static_cast<int>(p));
        };
        add(P::OrganizationDuo, "Duo (your organization)");
        if (WebView::SecurityKeySession::is_supported() && BitwardenProtocol::parse_webauthn_options(challenge.webauthn_options_json))
            add(P::WebAuthn, "Security key (FIDO2 / passkey)");
        add(P::YubiKey, "YubiKey OTP");
        add(P::Duo, "Duo");
        add(P::Authenticator, "Authenticator app");
        add(P::Email, challenge.email_hint.empty() ? QStringLiteral("Email") : QString("Email (%1)").arg(QString::fromStdString(challenge.email_hint)));

        int pick = m_bw_2fa_provider->findData(previous);
        if (pick < 0) {
            auto preferred = challenge.preferred_provider(m_bw_2fa_provider->findData(static_cast<int>(P::WebAuthn)) >= 0);
            pick = preferred ? m_bw_2fa_provider->findData(static_cast<int>(*preferred)) : 0;
        }
        m_bw_2fa_provider->setCurrentIndex(std::max(pick, 0));
    }
    m_bw_duo_auth_url = QString::fromStdString(challenge.duo_auth_url);
    m_bw_webauthn_options = challenge.webauthn_options_json;

    if (m_bw_2fa_provider->count() == 0) {
        m_bw_2fa_form->setRowVisible(m_bw_2fa_code, false);
        m_bw_2fa_send_btn->setVisible(false);
        m_bw_duo_btn->setVisible(false);
        m_bw_2fa_hint->setText(challenge.has_provider(BitwardenTwoFactorProvider::WebAuthn)
                ? "This account only has a security key for two-step login, and Superbird can't reach security keys on this system. "
                  "Add an authenticator app or email in Bitwarden's web vault, or sign in with an API key."
                : "This account's two-step login method isn't supported here. Sign in with an API key instead.");
        m_bw_status->clear();
        return;
    }

    update_bitwarden_2fa_method(fresh);
    m_bw_status->setText(fresh ? QString() : QString::fromStdString(error));
}

void ProviderSetupDialog::update_bitwarden_2fa_method(bool send_email_now)
{
    using P = BitwardenTwoFactorProvider;
    auto method = static_cast<P>(m_bw_2fa_provider->currentData().toInt());
    bool is_duo = method == P::Duo || method == P::OrganizationDuo;
    bool is_key = method == P::WebAuthn;
    m_bw_2fa_form->setRowVisible(m_bw_2fa_code, !is_duo && !is_key);
    m_bw_key_btn->setVisible(is_key);
    m_bw_2fa_send_btn->setVisible(method == P::Email);
    m_bw_duo_btn->setVisible(is_duo);
    m_bw_2fa_code->clear();

    switch (method) {
    case P::Authenticator:
        m_bw_2fa_code->setPlaceholderText("6-digit code");
        m_bw_2fa_hint->setText("Enter the code your authenticator app shows for Bitwarden.");
        break;
    case P::Email:
        m_bw_2fa_code->setPlaceholderText("Code from the email");
        m_bw_2fa_hint->setText("Bitwarden emails you a code for this sign-in.");
        break;
    case P::YubiKey:
        m_bw_2fa_code->setPlaceholderText("Touch your YubiKey");
        m_bw_2fa_hint->setText("Click the code field, then insert your YubiKey and touch it.");
        break;
    case P::Duo:
    case P::OrganizationDuo:
        m_bw_2fa_hint->setText("Duo opens in a new window. Approve the sign-in there and Superbird finishes it here.");
        break;
    case P::WebAuthn:
        m_bw_2fa_hint->setText("Plug in your security key, click Use Security Key, then touch the key when it blinks.");
        break;
    default:
        break;
    }
    if (!is_duo && !is_key)
        m_bw_2fa_code->setFocus();

    // Bitwarden no longer emails a code by itself, so ask for one as soon as email is the method.
    if (method == P::Email && send_email_now)
        send_bitwarden_email_code();
}

void ProviderSetupDialog::send_bitwarden_email_code()
{
    m_bw_2fa_send_btn->setEnabled(false);
    m_bw_status->setText("Asking Bitwarden to email a code…");
    PasswordManagerService::the().bitwarden().send_email_code([this, guard = QPointer(this)](bool ok, std::string err) {
        if (!guard)
            return;
        m_bw_2fa_send_btn->setEnabled(true);
        m_bw_2fa_send_btn->setText("Email Me a New Code");
        m_bw_status->setText(ok ? "Code sent. Check your email." : QString::fromStdString(err));
    });
}

void ProviderSetupDialog::start_bitwarden_security_key(bool use_app_id, std::string pin, Optional<u64> pin_device_id)
{
    auto options = BitwardenProtocol::parse_webauthn_options(m_bw_webauthn_options);
    if (!options) {
        m_bw_status->setText("Bitwarden didn't send what a security key needs. Try signing in again.");
        return;
    }
    if (m_security_key_session)
        m_security_key_session->cancel();

    auto region = static_cast<BitwardenRegion>(m_bw_region->currentData().toInt());
    auto endpoints = BitwardenEndpoints::for_region(region, m_bw_custom_url->text().trimmed().toStdString());
    auto client_data = BitwardenProtocol::build_webauthn_client_data(options->challenge, BitwardenProtocol::webauthn_origin(endpoints));
    auto client_data_hash = BitwardenProtocol::sha256(client_data);
    // Keys registered back when Bitwarden used FIDO U2F answer only for the old AppID.
    auto const& rp_id = use_app_id ? options->app_id : options->rp_id;

    WebView::SecurityKeyGetAssertionRequest request;
    request.client_data_hash = MUST(ByteBuffer::copy(client_data_hash.data(), client_data_hash.size()));
    request.rp_id = MUST(ByteBuffer::copy(rp_id.data(), rp_id.size()));
    for (auto const& id : options->allow_credential_ids)
        request.allow_credential_ids.append(MUST(ByteBuffer::copy(id.data(), id.size())));
    using UV = Web::WebAuthentication::UserVerificationRequirement;
    request.user_verification = options->user_verification == "required" ? UV::Required
        : options->user_verification == "preferred"                      ? UV::Preferred
                                                                         : UV::Discouraged;
    if (!pin.empty()) {
        request.pin = MUST(ByteBuffer::copy(pin.data(), pin.size()));
        request.pin_device_id = pin_device_id;
        cleanse_string(pin);
    }

    m_bw_key_btn->setEnabled(false);
    m_bw_status->setText("Touch your security key…");
    auto allowed = options->allow_credential_ids;
    bool can_retry_app_id = !use_app_id && !options->app_id.empty();
    m_security_key_session = WebView::SecurityKeySession::get_assertion(std::move(request),
        [this, guard = QPointer(this), client_data = std::move(client_data), allowed = std::move(allowed), use_app_id, can_retry_app_id](ErrorOr<Vector<WebView::SecurityKeyAssertion>, WebView::SecurityKeyError> result) mutable {
            if (!guard)
                return;
            Optional<u64> device = m_security_key_session ? m_security_key_session->device_that_wants_pin() : Optional<u64> {};
            m_security_key_session = nullptr;
            m_bw_key_btn->setEnabled(true);

            if (result.is_error()) {
                using E = WebView::SecurityKeyError;
                switch (result.error()) {
                case E::NoCredentials:
                    if (can_retry_app_id) {
                        start_bitwarden_security_key(true, {}, {});
                        return;
                    }
                    m_bw_status->setText("That key isn't registered with this Bitwarden account.");
                    return;
                case E::PinRequired:
                case E::PinInvalid: {
                    bool ok = false;
                    auto prompt = result.error() == E::PinInvalid ? QStringLiteral("That PIN didn't work. Enter your security key's PIN:")
                                                                  : QStringLiteral("Enter your security key's PIN:");
                    auto entered = QInputDialog::getText(this, "Security Key PIN", prompt, QLineEdit::Password, {}, &ok);
                    if (!ok || entered.isEmpty()) {
                        m_bw_status->clear();
                        return;
                    }
                    auto pin_utf8 = entered.toStdString();
                    start_bitwarden_security_key(use_app_id, std::move(pin_utf8), device);
                    return;
                }
                case E::PinBlocked:
                    m_bw_status->setText("The key is locked after too many wrong PINs. Unplug it and plug it back in.");
                    return;
                default:
                    m_bw_status->setText("The security key didn't answer. Try again, or pick another method.");
                    return;
                }
            }

            auto assertions = result.release_value();
            // The key may answer for several of its credentials; use one Bitwarden asked for.
            WebView::SecurityKeyAssertion const* chosen = nullptr;
            for (auto const& a : assertions) {
                std::vector<uint8_t> id(a.credential_id.bytes().begin(), a.credential_id.bytes().end());
                if (std::find(allowed.begin(), allowed.end(), id) != allowed.end()) {
                    chosen = &a;
                    break;
                }
            }
            if (!chosen && !assertions.is_empty())
                chosen = &assertions.first();
            if (!chosen) {
                m_bw_status->setText("The security key didn't answer. Try again, or pick another method.");
                return;
            }
            auto token = BitwardenProtocol::build_webauthn_token(
                { chosen->credential_id.data(), chosen->credential_id.size() },
                { chosen->authenticator_data.data(), chosen->authenticator_data.size() },
                client_data,
                { chosen->signature.data(), chosen->signature.size() },
                use_app_id);
            submit_bitwarden(static_cast<int>(BitwardenTwoFactorProvider::WebAuthn), std::move(token));
        });
}

void ProviderSetupDialog::forget_last_two_factor()
{
    if (m_bw_last_2fa)
        cleanse_string(m_bw_last_2fa->second);
    m_bw_last_2fa.reset();
}

void ProviderSetupDialog::open_bitwarden_duo()
{
    auto url = m_bw_duo_auth_url.toStdString();
    if (!BitwardenProtocol::is_valid_duo_auth_url(url)) {
        m_bw_status->setText("Bitwarden didn't send a Duo sign-in link. Try signing in again.");
        return;
    }
    auto provider = m_bw_2fa_provider->currentData().toInt();
    auto region = static_cast<BitwardenRegion>(m_bw_region->currentData().toInt());
    auto endpoints = BitwardenEndpoints::for_region(region, m_bw_custom_url->text().trimmed().toStdString());
    PasswordManagerService::the().begin_duo_wait(endpoints, [this, guard = QPointer(this), provider](std::string token) {
        if (!guard)
            return;
        raise();
        activateWindow();
        submit_bitwarden(provider, std::move(token));
    });
    m_bw_status->setText("Waiting for Duo…");
    if (on_open_url)
        on_open_url(m_bw_duo_auth_url);
}

QWidget* ProviderSetupDialog::build_local_vault_tab()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto* desc = new QLabel("Encrypted built-in vault stored locally in Passwords.db (Argon2id + AES-256-GCM). Zero plaintext domains or usernames on disk.", page);
    desc->setWordWrap(true);
    layout->addWidget(desc);

    auto* form = new QFormLayout;
    m_lv_passphrase = new QLineEdit(page);
    m_lv_passphrase->setEchoMode(QLineEdit::Password);
    m_lv_passphrase->setPlaceholderText("Choose a master passphrase");
    m_lv_confirm = new QLineEdit(page);
    m_lv_confirm->setEchoMode(QLineEdit::Password);
    m_lv_confirm->setPlaceholderText("Confirm master passphrase");
    form->addRow("Master Passphrase", m_lv_passphrase);
    form->addRow("Confirm", m_lv_confirm);
    layout->addLayout(form);

    m_lv_biometric = new QCheckBox("Enable Touch ID / OS Keyring unlock", page);
    // Opt-in: keeping the vault key in the OS keyring trades the passphrase for a login session.
    m_lv_biometric->setChecked(false);
    m_lv_biometric->setEnabled(Keyring::is_available());
    layout->addWidget(m_lv_biometric);

    // For a vault that already exists the box is a live setting, not a setup option: it shows
    // the vault's current choice and turns Touch ID on or off right away (needs it unlocked,
    // since enabling stores the decrypted vault key). `clicked` only fires on user input, so
    // refresh_status_labels() can set the state without looping back here.
    connect(m_lv_biometric, &QCheckBox::clicked, this, [this](bool checked) {
        auto& lv = PasswordManagerService::the().local_vault();
        if (!lv.is_configured())
            return;
        bool ok = lv.enable_biometric_unlock(checked);
        // Refresh first (it resets the checkbox to the stored setting and rewrites the status
        // line for an unlocked vault), then show what happened so the message isn't overwritten.
        refresh_status_labels();
        if (ok) {
            m_lv_status->setText(checked ? "Touch ID / OS Keyring unlock turned on." : "Touch ID / OS Keyring unlock turned off.");
        } else {
            m_lv_status->setText(lv.status() == ProviderState::Unlocked
                    ? "Couldn't save the vault key to the OS keyring."
                    : "Unlock Local Vault to change Touch ID / OS Keyring unlock.");
        }
    });

    m_lv_status = new QLabel(page);
    m_lv_status->setWordWrap(true);
    layout->addWidget(m_lv_status);

    auto* row1 = new QHBoxLayout;
    m_lv_setup_btn = new QPushButton("Create Local Vault", page);
    m_lv_reset_btn = new QPushButton("Reset Vault", page);
    row1->addWidget(m_lv_setup_btn);
    row1->addWidget(m_lv_reset_btn);
    row1->addStretch(1);
    layout->addLayout(row1);

    auto* row2 = new QHBoxLayout;
    m_lv_import_btn = new QPushButton("Import CSV (Apple / Chrome / Bitwarden / 1Password)…", page);
    m_lv_export_btn = new QPushButton("Export CSV…", page);
    row2->addWidget(m_lv_import_btn);
    row2->addWidget(m_lv_export_btn);
    layout->addLayout(row2);

    connect(m_lv_setup_btn, &QPushButton::clicked, this, [this] {
        auto p1 = m_lv_passphrase->text().toStdString();
        auto p2 = m_lv_confirm->text().toStdString();
        if (p1 != p2) {
            cleanse_string(p1);
            cleanse_string(p2);
            m_lv_status->setText("Passphrases do not match.");
            return;
        }
        std::string err;
        bool ok = PasswordManagerService::the().local_vault().setup_vault(p1, m_lv_biometric->isChecked(), err);
        cleanse_string(p1);
        cleanse_string(p2);
        m_lv_passphrase->clear();
        m_lv_confirm->clear();
        m_lv_status->setText(ok ? "Local Vault created and unlocked." : QString::fromStdString(err));
        refresh_status_labels();
    });

    connect(m_lv_import_btn, &QPushButton::clicked, this, [this] {
        auto& lv = PasswordManagerService::the().local_vault();
        if (lv.status() != ProviderState::Unlocked) {
            m_lv_status->setText("Unlock Local Vault before importing CSV.");
            return;
        }
        auto path = QFileDialog::getOpenFileName(this, "Import Passwords CSV", {}, "CSV Files (*.csv);;All Files (*)");
        if (path.isEmpty())
            return;
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            m_lv_status->setText("Could not open CSV file.");
            return;
        }
        auto bytes = file.readAll();
        size_t imported = 0;
        auto res = lv.import_csv({ bytes.constData(), static_cast<size_t>(bytes.size()) }, imported);
        if (res.detected_format == CsvFormat::Unknown)
            m_lv_status->setText("Unrecognized CSV header format.");
        else
            m_lv_status->setText(QString("Imported %1 (%2 skipped).").arg(login_count_text(imported)).arg(res.skipped_rows));
        refresh_status_labels();
    });

    connect(m_lv_export_btn, &QPushButton::clicked, this, [this] {
        auto& lv = PasswordManagerService::the().local_vault();
        if (lv.status() != ProviderState::Unlocked) {
            m_lv_status->setText("Unlock Local Vault before exporting CSV.");
            return;
        }
        auto answer = QMessageBox::warning(
            this,
            "Export Unencrypted Passwords",
            "Exporting writes all Local Vault logins as unencrypted plaintext CSV. Continue?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        auto path = QFileDialog::getSaveFileName(this, "Export Passwords CSV", "superbird-passwords.csv", "CSV Files (*.csv)");
        if (path.isEmpty())
            return;
        auto csv = lv.export_csv(CsvFormat::ApplePasswords);
        if (!csv) {
            m_lv_status->setText("Failed to export vault.");
            return;
        }
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            cleanse_string(*csv);
            m_lv_status->setText("Could not write CSV file.");
            return;
        }
        file.write(csv->data(), static_cast<qint64>(csv->size()));
        cleanse_string(*csv);
        m_lv_status->setText("Exported Local Vault to CSV.");
    });

    connect(m_lv_reset_btn, &QPushButton::clicked, this, [this] {
        auto answer = QMessageBox::warning(
            this,
            "Reset Local Vault",
            "This permanently deletes all items in Superbird's Local Vault. Continue?",
            QMessageBox::Yes | QMessageBox::No,
            QMessageBox::No);
        if (answer != QMessageBox::Yes)
            return;
        PasswordManagerService::the().local_vault().reset_vault();
        m_lv_status->setText("Local Vault reset.");
        refresh_status_labels();
    });

    return page;
}

QWidget* ProviderSetupDialog::build_onepassword_tab()
{
    auto* page = new QWidget(this);
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);

    auto* guidance = new QLabel(QString::fromStdString(OnePasswordProvider::setup_guidance()), page);
    guidance->setWordWrap(true);
    layout->addWidget(guidance);

    m_op_status = new QLabel(page);
    m_op_status->setWordWrap(true);
    layout->addWidget(m_op_status);

    m_op_connect_btn = new QPushButton("Connect / Refresh with 1Password Desktop", page);
    connect(m_op_connect_btn, &QPushButton::clicked, this, [this] {
        m_op_connect_btn->setEnabled(false);
        m_op_status->setText("Waiting for 1Password Desktop authorization…");
        PasswordManagerService::the().one_password().unlock({ UnlockMethod::DesktopDelegated, {} }, [this](bool ok, std::string err) {
            m_op_connect_btn->setEnabled(true);
            if (ok) {
                auto count = PasswordManagerService::the().one_password().all_credentials().size();
                m_op_status->setText(QString("Connected to 1Password (%1 indexed; no secrets are stored in Superbird).").arg(login_count_text(count)));
            } else {
                m_op_status->setText(QString::fromStdString(err));
            }
            refresh_status_labels();
        });
    });
    layout->addWidget(m_op_connect_btn);
    layout->addStretch(1);

    return page;
}

void ProviderSetupDialog::refresh_status_labels()
{
    auto& svc = PasswordManagerService::the();

    auto& bw = svc.bitwarden();
    m_bw_signout_btn->setEnabled(bw.is_configured());
    if (bw.status() == ProviderState::Unlocked)
        m_bw_status->setText(QString("Unlocked: %1 (%2).").arg(QString::fromStdString(bw.email()), login_count_text(bw.all_credentials().size())));
    else if (bw.is_configured() && m_bw_status->text().isEmpty())
        m_bw_status->setText(QString("Configured for %1 (locked).").arg(QString::fromStdString(bw.email())));

    auto& lv = svc.local_vault();
    // A vault is created once. Until it is reset, its passphrase is changed by unlocking it, not here.
    m_lv_setup_btn->setEnabled(!lv.is_configured());
    m_lv_passphrase->setEnabled(!lv.is_configured());
    m_lv_confirm->setEnabled(!lv.is_configured());
    m_lv_biometric->setEnabled(!lv.is_configured() && Keyring::is_available());
    m_lv_reset_btn->setEnabled(lv.is_configured());
    if (lv.is_configured()) {
        m_lv_biometric->setChecked(lv.biometric_unlock_enabled());
        bool can_change = Keyring::is_available() && lv.status() == ProviderState::Unlocked;
        m_lv_biometric->setEnabled(can_change);
        m_lv_biometric->setToolTip(can_change || !Keyring::is_available() ? QString {} : "Unlock Local Vault to change this.");
    } else {
        // Back to a setup option, off by default (e.g. right after Reset Vault).
        if (m_lv_was_configured)
            m_lv_biometric->setChecked(false);
        m_lv_biometric->setEnabled(Keyring::is_available());
        m_lv_biometric->setToolTip({});
    }
    m_lv_was_configured = lv.is_configured();
    m_lv_import_btn->setEnabled(lv.status() == ProviderState::Unlocked);
    m_lv_export_btn->setEnabled(lv.status() == ProviderState::Unlocked);
    if (lv.status() == ProviderState::Unlocked)
        m_lv_status->setText((lv.all_credentials().empty()
                ? QStringLiteral("Local Vault unlocked. No logins saved yet.")
                : QString("Local Vault unlocked (%1).").arg(login_count_text(lv.all_credentials().size()))));
    else if (lv.is_configured() && m_lv_status->text().isEmpty())
        m_lv_status->setText("Local Vault is configured (locked).");

    auto op_bin = OnePasswordProvider::find_op_binary();
    if (op_bin.isEmpty()) {
        m_op_status->setText("The 1Password command-line tool (op) wasn't found on your PATH or in Homebrew's folders.");
        m_op_connect_btn->setEnabled(false);
    } else if (svc.one_password().status() == ProviderState::Unlocked) {
        m_op_status->setText(QString("Connected via %1 (%2 indexed).").arg(op_bin, login_count_text(svc.one_password().all_credentials().size())));
        m_op_connect_btn->setEnabled(true);
    } else {
        m_op_status->setText(QString("Found 1Password CLI at %1. Click below to authorize with 1Password Desktop.").arg(op_bin));
        m_op_connect_btn->setEnabled(true);
    }
}

}
