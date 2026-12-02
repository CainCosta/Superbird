/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenCrypto.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenProtocol.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>
#include <UI/Qt/Superbird/Modules/Passwords/Storage/PasswordsStore.h>

#include <QObject>
#include <QTimer>

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Superbird::Passwords {

struct BitwardenLoginResult {
    bool ok { false };
    std::optional<BitwardenTwoFactorChallenge> challenge;
    std::string error;
};

using BitwardenLoginCallback = std::function<void(BitwardenLoginResult)>;

class BitwardenProvider final
    : public QObject
    , public PasswordProvider {
    Q_OBJECT

public:
    explicit BitwardenProvider(PasswordsStore& store, QObject* parent = nullptr);
    virtual ~BitwardenProvider() override;

    // ^PasswordProvider
    virtual ProviderKind kind() const override { return ProviderKind::Bitwarden; }
    virtual std::string account_id() const override { return m_email; }
    virtual std::string display_label() const override;
    virtual ProviderState status() const override { return m_state; }
    virtual ProviderCapabilities capabilities() const override;
    virtual std::string last_error() const override { return m_last_error; }
    virtual int64_t last_sync_time() const override { return m_last_sync_time; }

    virtual void unlock(UnlockRequest const& request, StatusCallback callback) override;
    virtual void lock() override;
    virtual void sync(StatusCallback callback) override;

    virtual std::vector<CredentialSummary> match_for_url(std::string_view url) const override;
    virtual std::vector<CredentialSummary> search(std::string_view query) const override;
    virtual std::vector<CredentialSummary> all_credentials() const override;

    virtual void reveal_secret(std::string_view id, SecretCallback callback) override;
    virtual void create_login(NewLogin const& login, WriteCallback callback) override;
    virtual void update_login(std::string_view id, UpdatedLogin const& update, WriteCallback callback) override;

    // Bitwarden-specific authentication & account config
    bool is_configured() const;
    bool has_biometric_unlock() const;
    // The user's Touch ID / OS Keyring choice for this account (independent of whether the item exists).
    bool biometric_unlock_enabled() const { return m_biometric_enabled; }
    BitwardenRegion region() const { return m_region; }
    std::string const& custom_server_url() const { return m_custom_server_url; }
    std::string const& email() const { return m_email; }

    void login_with_password(
        BitwardenRegion region,
        std::string_view custom_server_url,
        std::string_view email,
        std::string_view master_password,
        std::optional<int> two_factor_provider,
        std::optional<std::string_view> two_factor_token,
        std::optional<std::string_view> new_device_otp,
        bool enable_biometric,
        bool remember_device,
        BitwardenLoginCallback callback);

    void login_with_api_key(
        BitwardenRegion region,
        std::string_view custom_server_url,
        std::string_view email,
        std::string_view client_id,
        std::string_view client_secret,
        std::string_view master_password,
        bool enable_biometric,
        BitwardenLoginCallback callback);

    void sign_out();

    // Passkeys (`login.fido2Credentials`) of the unlocked vault, with their private keys.
    std::vector<BitwardenPasskey> passkeys() const;
    // Why a passkey write failed, so that the user is told what actually happened.
    enum class PasskeyWriteFailure {
        None,
        VaultLocked,
        // The session with the server ended, so the user has to sign in again.
        SessionEnded,
        // The server could not be reached.
        Unreachable,
        // The server answered with an error.
        Refused,
        // The server answered that it took the change, but its copy of the login shows otherwise.
        NotApplied,
        // Superbird could not build the change.
        Other,
    };
    using PasskeyWriteCallback = std::function<void(bool ok, PasskeyWriteFailure failure, std::string error)>;
    // Puts a new passkey in the site's one matching login that has none yet, else in a new login.
    void save_passkey(BitwardenPasskey const& passkey, PasskeyWriteCallback callback);
    void remove_passkey(std::vector<uint8_t> const& credential_id, PasskeyWriteCallback callback);

    // Turns Touch ID / keyring unlock on or off for the unlocked account.
    bool enable_biometric_unlock(bool enable);
    // Signs in to the server again with the master password, for a session that ended while
    // the vault stayed unlocked (e.g. after a Touch ID unlock).
    void reconnect_with_password(std::string_view master_password, StatusCallback callback);

    // A password sign-in that's waiting on a second step (two-step login or new-device code).
    bool has_pending_login() const { return m_pending_login.has_value(); }
    std::optional<BitwardenTwoFactorChallenge> const& pending_challenge() const { return m_pending_challenge; }
    void cancel_pending_login();
    // Emails a two-step login code, or a fresh new-device code, for the pending sign-in.
    void send_email_code(StatusCallback callback);
    void resend_new_device_code(StatusCallback callback);

    // The server ended the sign-in session (refresh token expired or revoked). The cached vault
    // still unlocks; the next master password unlock signs in again in the background.
    bool session_expired() const { return m_session_expired; }
    // Whether this device skips two-step login for the account (Bitwarden's "remember me").
    bool remembers_device() const;
    BitwardenEndpoints endpoints() const { return BitwardenEndpoints::for_region(m_region, m_custom_server_url); }

    std::function<void()> on_changed;

private:
    void load_persisted_account_config();
    void save_persisted_account_config();
    std::string ensure_device_identifier();
    std::optional<std::string> keyring_account() const;
    bool store_user_key_in_keyring(BitwardenSymmetricKey const& key);
    void delete_user_key_from_keyring();
    void delete_retired_user_key();
    bool key_fits_account(BitwardenSymmetricKey const& key, bool from_legacy) const;
    struct ReconnectMaterial {
        std::string master_password_hash;
        BitwardenSymmetricKey master_key; // stretched; seals the remember token
    };
    std::optional<std::string> remember_token_for(BitwardenEndpoints const&, std::string const& email, BitwardenSymmetricKey const& master_key) const;
    // An empty token or no key forgets the device.
    void set_remember_token(BitwardenEndpoints const&, std::string const& email, std::string_view token, BitwardenSymmetricKey const* master_key);
    void clear_pending_login();
    void clear_reconnect_material();
    void reauthenticate(ReconnectMaterial, StatusCallback callback = {});
    void mark_session_expired(std::string message);
    void send_http(BitwardenHttpRequest const& req, std::function<void(int status, std::string const& body, std::string net_error)> callback);
    void ensure_valid_access_token(std::function<void(bool ok, std::string error)> callback);
    void decrypt_cached_ciphers();
    void remember_cipher(BitwardenRawCipher const& raw);
    // A sign-in that went wrong: back to Locked (or Unconfigured), and the error to the callback.
    void fail_login(std::string error, BitwardenLoginCallback const& callback);
    // A sign-in that got the vault key: keeps Touch ID as asked, saves the account and tokens, then syncs.
    void finish_login(bool enable_biometric, BitwardenLoginCallback callback);
    // Takes the server's answer to a create or update: keeps the cipher it sends back and reports the login.
    void finish_login_write(int status, std::string const& body, std::string const& net_err, std::string_view action, std::string_view done, WriteCallback const& callback);
    void clear_passkeys();
    std::optional<std::string> login_for_new_passkey(BitwardenPasskey const& passkey) const;
    PasskeyWriteFailure token_failure(std::string const& error) const;
    void send_cipher_write(BitwardenHttpRequest const& req, PasskeyWriteCallback callback, std::vector<uint8_t> credential_id, bool expect_passkey);
    // Whether the last token renewal failed because the server could not be reached.
    bool m_token_renewal_was_unreachable { false };
    void apply_sync_result(BitwardenSyncResult const& sync_result);
    void clear_decrypted_memory();
    void save_tokens_encrypted();
    void load_tokens_encrypted();
    static std::string serialize_raw_cipher(BitwardenRawCipher const& c);
    static std::optional<BitwardenRawCipher> deserialize_raw_cipher(std::string_view json);

    PasswordsStore& m_store;
    QTimer* m_periodic_sync_timer { nullptr };

    ProviderState m_state { ProviderState::Unconfigured };
    std::string m_last_error;
    int64_t m_last_sync_time { 0 };

    BitwardenRegion m_region { BitwardenRegion::US };
    std::string m_custom_server_url;
    std::string m_email;
    std::string m_device_identifier;
    BitwardenKdfConfig m_kdf;
    std::string m_protected_symmetric_key;
    std::string m_encrypted_private_key;
    std::map<std::string, std::string> m_encrypted_org_keys;
    bool m_biometric_enabled { false };

    // Runtime secrets (cleansed on lock / destroy)
    BitwardenSymmetricKey m_user_key;
    std::map<std::string, BitwardenSymmetricKey> m_org_keys;
    std::string m_access_token;
    std::string m_refresh_token;
    std::string m_api_client_id;
    std::string m_api_client_secret;
    int64_t m_access_token_expiry { 0 };

    std::map<std::string, BitwardenDecryptedLogin> m_logins;
    // The ciphers as the server last sent them (still encrypted), for updates that keep what Superbird does not model.
    std::map<std::string, BitwardenRawCipher> m_raw_ciphers;
    std::vector<BitwardenPasskey> m_passkeys;

    struct PendingLogin {
        BitwardenEndpoints endpoints;
        std::string email;
        std::string master_password_hash;
        int64_t started { 0 };
    };
    std::optional<PendingLogin> m_pending_login;
    std::optional<BitwardenTwoFactorChallenge> m_pending_challenge;
    QTimer* m_pending_login_timer { nullptr };
    // From the last master password unlock, until its first sync shows whether the session lives.
    std::optional<ReconnectMaterial> m_reconnect;
    bool m_session_expired { false };
    bool m_reauthenticating { false };
    // Callers waiting on a token refresh that's already in flight, so one refresh serves them all.
    std::vector<std::function<void(bool, std::string)>> m_token_waiters;
};

}
