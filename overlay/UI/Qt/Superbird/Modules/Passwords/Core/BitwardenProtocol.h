/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenCrypto.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Superbird::Passwords {

enum class BitwardenRegion : uint8_t {
    US = 0,
    EU = 1,
    Custom = 2,
};

struct BitwardenEndpoints {
    std::string identity_url;
    std::string api_url;
    std::string vault_url;

    static BitwardenEndpoints for_region(BitwardenRegion region, std::string_view custom_base_url = {});
};

// Bitwarden's TwoFactorProviderType values.
enum class BitwardenTwoFactorProvider : int {
    Authenticator = 0,
    Email = 1,
    Duo = 2,
    YubiKey = 3,
    U2f = 4,
    Remember = 5,
    OrganizationDuo = 6,
    WebAuthn = 7,
    RecoveryCode = 8,
};

struct BitwardenTwoFactorChallenge {
    bool is_new_device_verification { false };
    std::vector<int> available_providers; // BitwardenTwoFactorProvider values the account has turned on
    std::string message;

    // Per-provider details the server sends with the challenge.
    std::string email_hint;              // Email: the masked address the code goes to
    std::string duo_auth_url;            // Duo / OrganizationDuo: the Universal Prompt to open
    std::string webauthn_options_json;   // WebAuthn: the assertion options, as JSON
    std::string sso_email_2fa_session_token;

    bool has_provider(BitwardenTwoFactorProvider p) const;
    // The method to show first: the strongest one Superbird can do, like Bitwarden's own apps.
    std::optional<BitwardenTwoFactorProvider> preferred_provider(bool webauthn_supported) const;
};

// A security key (WebAuthn) two-step login request, from the challenge's options.
struct BitwardenWebAuthnRequest {
    std::string challenge;                              // base64url, as the server sent it
    std::string rp_id;                                  // e.g. "bitwarden.com"
    std::string app_id;                                 // FIDO U2F AppID for keys registered before WebAuthn, if any
    std::vector<std::vector<uint8_t>> allow_credential_ids;
    std::string user_verification { "discouraged" };    // "required", "preferred" or "discouraged"
};

struct BitwardenTokenResponse {
    bool ok { false };
    std::string access_token;
    std::string refresh_token;
    int64_t expires_in { 3600 };
    std::string protected_symmetric_key; // `Key`
    std::string private_key;             // `PrivateKey`
    BitwardenKdfConfig kdf;
    std::optional<BitwardenTwoFactorChallenge> challenge;
    // `TwoFactorToken`: issued when the request asked the server to remember this device.
    std::string two_factor_remember_token;
    // The server turned down a refresh token or API key for good (not a network or server hiccup).
    bool credentials_rejected { false };
    std::string error;
};

struct BitwardenRawCipher {
    std::string id;
    std::string organization_id;
    int type { 1 }; // 1 = Login
    std::string encrypted_key;
    std::string encrypted_name;
    std::string encrypted_username;
    std::string encrypted_password;
    std::string encrypted_totp;
    std::string encrypted_notes;
    bool favorite { false };
    bool deleted { false };
    struct RawUri {
        std::string encrypted_uri;
        UriMatchType match_type { UriMatchType::BaseDomain };
    };
    std::vector<RawUri> uris;
    // The cipher as the server sent it. An update starts from it, so that what Superbird does not model (folder,
    // custom fields, password history, passkeys, the item key) survives.
    std::string raw_json;
};

// A passkey in a Bitwarden login (`login.fido2Credentials[]`), decrypted. Bitwarden keeps only ES256 (P-256) keys.
struct BitwardenPasskey {
    std::string cipher_id;
    std::vector<uint8_t> credential_id;
    // The P-256 private key as a DER PKCS #8 PrivateKeyInfo.
    std::vector<uint8_t> private_key;
    std::string rp_id;
    std::string rp_name;
    std::optional<std::vector<uint8_t>> user_handle;
    std::string user_name;
    std::string user_display_name;
    uint32_t counter { 0 };
    bool discoverable { true };
    // ISO 8601, as Bitwarden keeps it. Empty when unknown.
    std::string creation_date;

    void cleanse();
};

// What an update of an existing cipher changes. Everything else in the cipher stays as the server has it.
struct BitwardenCipherEdit {
    // The login fields as they should be after the update.
    std::optional<NewLogin> login;
    // Puts the passkey in a login that has none yet (Bitwarden keeps one per login). A login with any passkey, even
    // one Superbird cannot read, is never changed this way.
    std::optional<BitwardenPasskey> set_passkey;
    // Takes the passkey with this credential ID out of the login.
    std::optional<std::vector<uint8_t>> remove_passkey_id;
};

struct BitwardenSyncResult {
    bool ok { false };
    std::string profile_email;
    std::string protected_symmetric_key;
    std::string encrypted_private_key;
    std::map<std::string, std::string> encrypted_org_keys; // org_id -> RSA-encrypted key
    std::vector<BitwardenRawCipher> ciphers;
    std::string error;
};

struct BitwardenDecryptedLogin {
    CredentialSummary summary;
    CredentialSecret secret;
    std::string organization_id;
};

struct BitwardenHttpRequest {
    std::string method; // GET, POST, PUT
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
};

class BitwardenProtocol {
public:
    static constexpr std::string_view CLIENT_NAME = "desktop";
    static constexpr std::string_view CLIENT_VERSION = "2026.1.0";

    static std::string device_type_code();
    static std::string url_encode(std::string_view input);
    static std::string json_escape(std::string_view input);

    static BitwardenHttpRequest build_prelogin_request(
        BitwardenEndpoints const& endpoints,
        std::string_view email);

    static std::optional<BitwardenKdfConfig> parse_prelogin_response(std::string_view json);

    static BitwardenHttpRequest build_password_token_request(
        BitwardenEndpoints const& endpoints,
        std::string_view email,
        std::string_view master_password_hash,
        std::string_view device_identifier,
        std::string_view device_name,
        std::optional<int> two_factor_provider = std::nullopt,
        std::optional<std::string_view> two_factor_token = std::nullopt,
        std::optional<std::string_view> new_device_otp = std::nullopt,
        bool remember_two_factor = false);

    // Asks the server to email a two-step login code to the account (it no longer sends one by itself).
    static BitwardenHttpRequest build_send_email_login_request(
        BitwardenEndpoints const& endpoints,
        std::string_view email,
        std::string_view master_password_hash,
        std::string_view device_identifier,
        std::string_view sso_email_2fa_session_token = {});

    // Asks the server for a fresh new-device verification code.
    static BitwardenHttpRequest build_resend_new_device_otp_request(
        BitwardenEndpoints const& endpoints,
        std::string_view email,
        std::string_view master_password_hash,
        std::string_view device_identifier);

    static std::optional<BitwardenWebAuthnRequest> parse_webauthn_options(std::string_view options_json);
    // The web vault's origin: the server only accepts security key answers made for it.
    static std::string webauthn_origin(BitwardenEndpoints const& endpoints);
    // `{"type":"webauthn.get","challenge":...,"origin":...,"crossOrigin":false}`. Its SHA-256 goes to the key.
    static std::string build_webauthn_client_data(std::string_view challenge_b64url, std::string_view origin);
    static std::vector<uint8_t> sha256(std::string_view data);
    // The two-step token Bitwarden expects for provider 7, as its web connector builds it.
    static std::string build_webauthn_token(
        std::span<uint8_t const> credential_id,
        std::span<uint8_t const> authenticator_data,
        std::string_view client_data_json,
        std::span<uint8_t const> signature,
        bool used_app_id);
    static std::optional<std::vector<uint8_t>> base64url_decode(std::string_view input);

    // Duo's Universal Prompt ends on the web vault's duo-redirect-connector page with `code` and
    // `state` in the query. Returns the two-step token ("code|state") when `url` is that page.
    static std::optional<std::string> duo_token_from_redirect(std::string_view url, BitwardenEndpoints const& endpoints);
    // Only Duo's own prompt pages (https://api-XXXX.duosecurity.com or duofederal.com) get opened.
    static bool is_valid_duo_auth_url(std::string_view url);

    static BitwardenHttpRequest build_api_key_token_request(
        BitwardenEndpoints const& endpoints,
        std::string_view client_id,
        std::string_view client_secret,
        std::string_view device_identifier,
        std::string_view device_name);

    static BitwardenHttpRequest build_refresh_token_request(
        BitwardenEndpoints const& endpoints,
        std::string_view refresh_token);

    static BitwardenTokenResponse parse_token_response(int http_status, std::string_view json);

    static BitwardenHttpRequest build_sync_request(
        BitwardenEndpoints const& endpoints,
        std::string_view access_token);

    static BitwardenSyncResult parse_sync_response(int http_status, std::string_view json);

    static std::optional<BitwardenDecryptedLogin> decrypt_cipher(
        BitwardenRawCipher const& cipher,
        BitwardenSymmetricKey const& user_key,
        std::map<std::string, BitwardenSymmetricKey> const& org_keys,
        std::string_view account_id);

    static std::map<std::string, BitwardenSymmetricKey> unwrap_organization_keys(
        std::string_view encrypted_private_key,
        std::map<std::string, std::string> const& encrypted_org_keys,
        BitwardenSymmetricKey const& user_key);

    static std::optional<BitwardenHttpRequest> build_create_cipher_request(
        BitwardenEndpoints const& endpoints,
        std::string_view access_token,
        NewLogin const& login,
        BitwardenSymmetricKey const& user_key);

    static std::optional<BitwardenHttpRequest> build_update_cipher_request(
        BitwardenEndpoints const& endpoints,
        std::string_view access_token,
        std::string_view cipher_id,
        NewLogin const& full_login,
        BitwardenSymmetricKey const& user_key);

    // Updates `existing` from its raw_json, changing only what `edit` names. Values are encrypted with the key the
    // cipher already uses (its item key, else its organization's key, else the user key). A changed password goes
    // into the password history, and each new URI gets the checksum that newer Bitwarden clients check.
    static std::optional<BitwardenHttpRequest> build_edit_cipher_request(
        BitwardenEndpoints const& endpoints,
        std::string_view access_token,
        BitwardenRawCipher const& existing,
        BitwardenCipherEdit const& edit,
        BitwardenSymmetricKey const& user_key,
        std::map<std::string, BitwardenSymmetricKey> const& org_keys);

    // A new login for the passkey's site, holding the passkey.
    static std::optional<BitwardenHttpRequest> build_create_passkey_cipher_request(
        BitwardenEndpoints const& endpoints,
        std::string_view access_token,
        BitwardenPasskey const& passkey,
        BitwardenSymmetricKey const& user_key);

    // The ES256 passkeys of a login. Ones that do not decrypt, or of another key type, are left out.
    static std::vector<BitwardenPasskey> decrypt_passkeys(
        BitwardenRawCipher const& cipher,
        BitwardenSymmetricKey const& user_key,
        std::map<std::string, BitwardenSymmetricKey> const& org_keys);

    // How many passkeys the server's copy of a login holds, also ones that decrypt_passkeys leaves out.
    static size_t stored_passkey_count(BitwardenRawCipher const& cipher);

    // Bitwarden's text form of a credential ID: a UUID when it is 16 bytes, else "b64." and base64url.
    static std::string passkey_credential_id_to_string(std::span<uint8_t const> credential_id);
    static std::optional<std::vector<uint8_t>> passkey_credential_id_from_string(std::string_view text);

    static std::optional<BitwardenRawCipher> parse_single_cipher_response(int http_status, std::string_view json);
};

}
