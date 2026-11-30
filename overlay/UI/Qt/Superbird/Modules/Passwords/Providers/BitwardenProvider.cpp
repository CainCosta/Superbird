/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/KeyringScope.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/UriMatcher.h>
#include <UI/Qt/Superbird/Modules/Passwords/Keyring/Keyring.h>
#include <UI/Qt/Superbird/Modules/Passwords/Providers/BitwardenProvider.h>

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPointer>

#include <curl/curl.h>

#include <chrono>
#include <mutex>
#include <thread>

namespace Superbird::Passwords {

namespace {

constexpr std::string_view STORE_NS = "bitwarden";
constexpr std::string_view KEYRING_SERVICE = "org.superbird.Superbird.Bitwarden";
constexpr int PERIODIC_SYNC_INTERVAL_MS = 15 * 60 * 1000;
// What outlives signing out: this install's device identity and the per-account "remember this
// device" tokens, as in Bitwarden's own apps. A fresh device id on every sign-in would make the
// server ask for a new-device code each time.
constexpr std::string_view DEVICE_NS = "bitwarden_device";
// How long a sign-in may sit waiting on its second step before the password has to be typed again.
constexpr int64_t PENDING_LOGIN_TTL_SECONDS = 15 * 60;
constexpr std::string_view SESSION_EXPIRED_MESSAGE = "Your Bitwarden session ended. Unlock with your master password to reconnect and sync.";

int64_t now_epoch()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

QString to_qstr(std::string_view s)
{
    return QString::fromUtf8(s.data(), static_cast<qsizetype>(s.size()));
}

std::string from_qstr(QString const& s)
{
    auto utf8 = s.toUtf8();
    return std::string(utf8.constData(), static_cast<size_t>(utf8.size()));
}

} // namespace

BitwardenProvider::BitwardenProvider(PasswordsStore& store, QObject* parent)
    : QObject(parent)
    , m_store(store)
    , m_periodic_sync_timer(new QTimer(this))
{
    static std::once_flag curl_init_once;
    std::call_once(curl_init_once, [] {
        curl_global_init(CURL_GLOBAL_DEFAULT);
    });
    m_periodic_sync_timer->setInterval(PERIODIC_SYNC_INTERVAL_MS);
    m_pending_login_timer = new QTimer(this);
    m_pending_login_timer->setSingleShot(true);
    connect(m_pending_login_timer, &QTimer::timeout, this, [this] {
        clear_pending_login();
        if (on_changed)
            on_changed();
    });
    connect(m_periodic_sync_timer, &QTimer::timeout, this, [this] {
        if (m_state == ProviderState::Unlocked)
            sync({});
    });

    load_persisted_account_config();
    m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
}

BitwardenProvider::~BitwardenProvider()
{
    clear_pending_login();
    clear_reconnect_material();
    clear_decrypted_memory();
}

std::string BitwardenProvider::display_label() const
{
    if (m_email.empty())
        return "Bitwarden";
    return "Bitwarden (" + m_email + ")";
}

ProviderCapabilities BitwardenProvider::capabilities() const
{
    return {
        .can_sync = true,
        .can_create = true,
        .can_update = true,
        .supports_biometric_unlock = has_biometric_unlock(),
        .supports_totp = true,
    };
}

bool BitwardenProvider::is_configured() const
{
    return !m_email.empty() && !m_protected_symmetric_key.empty();
}

std::optional<std::string> BitwardenProvider::keyring_account() const
{
    if (m_email.empty())
        return std::nullopt;
    auto scope = m_store.keyring_scope();
    if (!scope)
        return std::nullopt;
    return scoped_keyring_account(*scope, m_email);
}

bool BitwardenProvider::has_biometric_unlock() const
{
    if (!is_configured() || !m_biometric_enabled || !Keyring::is_available())
        return false;
    auto account = keyring_account();
    if (!account)
        return false;
    // Builds before per-profile scoping used the bare email as the account name.
    return Keyring::has_secret(KEYRING_SERVICE, *account) || Keyring::has_secret(KEYRING_SERVICE, m_email);
}

bool BitwardenProvider::store_user_key_in_keyring(BitwardenSymmetricKey const& key)
{
    auto account = keyring_account();
    if (!account || !key.is_valid())
        return false;
    auto key_bytes = key.to_bytes();
    if (!Keyring::store_secret(KEYRING_SERVICE, *account, key_bytes.span(), true))
        return false;
    m_store.set_meta_string(STORE_NS, "keyring_scoped", "1");
    delete_retired_user_key();
    return true;
}

void BitwardenProvider::delete_retired_user_key()
{
    if (m_email.empty())
        return;
    if (auto retired = m_store.retired_keyring_scope())
        Keyring::delete_secret(KEYRING_SERVICE, scoped_keyring_account(*retired, m_email));
}

void BitwardenProvider::delete_user_key_from_keyring()
{
    if (auto account = keyring_account())
        Keyring::delete_secret(KEYRING_SERVICE, *account);
    delete_retired_user_key();
    // Same as Local Vault: a profile that had Touch ID on before scoping and hasn't stored a
    // scoped item since may be relying on the bare-email item, so signing out or turning Touch ID
    // off removes it as well. Another profile on the same account just needs its password once.
    if (m_biometric_enabled && !m_email.empty() && m_store.get_meta_string(STORE_NS, "keyring_scoped") != "1")
        Keyring::delete_secret(KEYRING_SERVICE, m_email);
}

bool BitwardenProvider::key_fits_account(BitwardenSymmetricKey const& key, bool from_legacy) const
{
    // The private key is a MAC'd EncString under the user key, so it decrypting proves the key.
    if (!m_encrypted_private_key.empty())
        return BitwardenCrypto::decrypt_bytes(m_encrypted_private_key, key).has_value();
    // Nothing to check against: trust this profile's own item, never the shared legacy one.
    return !from_legacy;
}

std::string BitwardenProvider::ensure_device_identifier()
{
    if (!m_device_identifier.empty())
        return m_device_identifier;
    if (auto saved = m_store.get_meta_string(DEVICE_NS, "device_id"); saved && !saved->empty()) {
        m_device_identifier = *saved;
        return m_device_identifier;
    }
    // Builds before the device namespace kept the id with the account, which signing out deleted.
    if (auto legacy = m_store.get_meta_string(STORE_NS, "device_id"); legacy && !legacy->empty()) {
        m_device_identifier = *legacy;
        m_store.set_meta_string(DEVICE_NS, "device_id", m_device_identifier);
        return m_device_identifier;
    }
    uint8_t b[16] {};
    random_bytes(b);
    static constexpr char HEX[] = "0123456789abcdef";
    std::string id;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10)
            id.push_back('-');
        id.push_back(HEX[(b[i] >> 4) & 0x0F]);
        id.push_back(HEX[b[i] & 0x0F]);
    }
    m_device_identifier = id;
    m_store.set_meta_string(DEVICE_NS, "device_id", id);
    return m_device_identifier;
}

void BitwardenProvider::load_persisted_account_config()
{
    auto cfg_str = m_store.get_meta_string(STORE_NS, "account_config");
    if (!cfg_str)
        return;
    auto obj = QJsonDocument::fromJson(QByteArray::fromStdString(*cfg_str)).object();
    m_region = static_cast<BitwardenRegion>(obj["region"].toInt(0));
    m_custom_server_url = from_qstr(obj["custom_server_url"].toString());
    m_email = from_qstr(obj["email"].toString());
    m_device_identifier = from_qstr(obj["device_identifier"].toString());
    if (!m_device_identifier.empty() && !m_store.get_meta_string(DEVICE_NS, "device_id"))
        m_store.set_meta_string(DEVICE_NS, "device_id", m_device_identifier);
    m_protected_symmetric_key = from_qstr(obj["protected_symmetric_key"].toString());
    m_encrypted_private_key = from_qstr(obj["encrypted_private_key"].toString());
    m_biometric_enabled = obj["biometric_enabled"].toBool(false);
    m_last_sync_time = obj["last_sync_time"].toInteger(0);

    m_kdf.type = static_cast<BitwardenKdfType>(obj["kdf_type"].toInt(0));
    m_kdf.iterations = static_cast<uint32_t>(obj["kdf_iterations"].toInt(600000));
    m_kdf.memory_mb = static_cast<uint32_t>(obj["kdf_memory_mb"].toInt(64));
    m_kdf.parallelism = static_cast<uint32_t>(obj["kdf_parallelism"].toInt(4));

    m_encrypted_org_keys.clear();
    auto orgs = obj["encrypted_org_keys"].toObject();
    for (auto it = orgs.begin(); it != orgs.end(); ++it)
        m_encrypted_org_keys.emplace(from_qstr(it.key()), from_qstr(it.value().toString()));
}

void BitwardenProvider::save_persisted_account_config()
{
    QJsonObject obj;
    obj["region"] = static_cast<int>(m_region);
    obj["custom_server_url"] = to_qstr(m_custom_server_url);
    obj["email"] = to_qstr(m_email);
    obj["device_identifier"] = to_qstr(ensure_device_identifier());
    obj["protected_symmetric_key"] = to_qstr(m_protected_symmetric_key);
    obj["encrypted_private_key"] = to_qstr(m_encrypted_private_key);
    obj["biometric_enabled"] = m_biometric_enabled;
    obj["last_sync_time"] = static_cast<qint64>(m_last_sync_time);
    obj["kdf_type"] = static_cast<int>(m_kdf.type);
    obj["kdf_iterations"] = static_cast<int>(m_kdf.iterations);
    obj["kdf_memory_mb"] = static_cast<int>(m_kdf.memory_mb);
    obj["kdf_parallelism"] = static_cast<int>(m_kdf.parallelism);

    QJsonObject orgs;
    for (auto const& [oid, okey] : m_encrypted_org_keys)
        orgs[to_qstr(oid)] = to_qstr(okey);
    obj["encrypted_org_keys"] = orgs;

    m_store.set_meta_string(STORE_NS, "account_config", QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString());
}

void BitwardenProvider::save_tokens_encrypted()
{
    if (!m_user_key.is_valid())
        return;
    QJsonObject obj;
    obj["refresh_token"] = to_qstr(m_refresh_token);
    obj["api_client_id"] = to_qstr(m_api_client_id);
    obj["api_client_secret"] = to_qstr(m_api_client_secret);
    std::string plain = QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString();
    auto enc = BitwardenCrypto::encrypt_string(plain, m_user_key);
    cleanse_string(plain);
    if (enc)
        m_store.set_meta_string(STORE_NS, "encrypted_tokens", *enc);
}

void BitwardenProvider::load_tokens_encrypted()
{
    if (!m_user_key.is_valid())
        return;
    auto enc = m_store.get_meta_string(STORE_NS, "encrypted_tokens");
    if (!enc)
        return;
    auto plain = BitwardenCrypto::decrypt_string(*enc, m_user_key);
    if (!plain)
        return;
    auto obj = QJsonDocument::fromJson(QByteArray::fromStdString(*plain)).object();
    cleanse_string(*plain);
    m_refresh_token = from_qstr(obj["refresh_token"].toString());
    m_api_client_id = from_qstr(obj["api_client_id"].toString());
    m_api_client_secret = from_qstr(obj["api_client_secret"].toString());
}

namespace {

// Scoped to the server too: a token is only ever sent back to the server that issued it.
std::string remember_key(BitwardenEndpoints const& endpoints, std::string const& email)
{
    return "remember:" + endpoints.identity_url + "|" + email;
}

}

std::optional<std::string> BitwardenProvider::remember_token_for(BitwardenEndpoints const& endpoints, std::string const& email, BitwardenSymmetricKey const& master_key) const
{
    if (email.empty() || !master_key.is_valid())
        return std::nullopt;
    auto sealed = m_store.get_meta_string(DEVICE_NS, remember_key(endpoints, email));
    if (!sealed || sealed->empty())
        return std::nullopt;
    // Sealed under the stretched master key, so the token is no use without the master password.
    auto token = BitwardenCrypto::decrypt_string(*sealed, master_key);
    if (!token || token->empty())
        return std::nullopt;
    return token;
}

void BitwardenProvider::set_remember_token(BitwardenEndpoints const& endpoints, std::string const& email, std::string_view token, BitwardenSymmetricKey const* master_key)
{
    if (email.empty())
        return;
    if (token.empty() || !master_key || !master_key->is_valid()) {
        m_store.set_meta_string(DEVICE_NS, remember_key(endpoints, email), {});
        return;
    }
    auto sealed = BitwardenCrypto::encrypt_string(token, *master_key);
    m_store.set_meta_string(DEVICE_NS, remember_key(endpoints, email), sealed ? *sealed : std::string {});
}

bool BitwardenProvider::remembers_device() const
{
    if (m_email.empty())
        return false;
    auto sealed = m_store.get_meta_string(DEVICE_NS, remember_key(endpoints(), m_email));
    return sealed && !sealed->empty();
}

void BitwardenProvider::clear_pending_login()
{
    if (m_pending_login)
        cleanse_string(m_pending_login->master_password_hash);
    m_pending_login.reset();
    m_pending_challenge.reset();
    m_pending_login_timer->stop();
}

void BitwardenProvider::clear_reconnect_material()
{
    if (m_reconnect) {
        cleanse_string(m_reconnect->master_password_hash);
        m_reconnect->master_key.clear();
    }
    m_reconnect.reset();
}

void BitwardenProvider::cancel_pending_login()
{
    clear_pending_login();
}

void BitwardenProvider::send_email_code(StatusCallback callback)
{
    if (!m_pending_login || now_epoch() - m_pending_login->started > PENDING_LOGIN_TTL_SECONDS) {
        clear_pending_login();
        if (callback)
            callback(false, "Sign in again to get a new code.");
        return;
    }
    std::string sso_token = m_pending_challenge ? m_pending_challenge->sso_email_2fa_session_token : std::string {};
    auto req = BitwardenProtocol::build_send_email_login_request(
        m_pending_login->endpoints, m_pending_login->email, m_pending_login->master_password_hash, ensure_device_identifier(), sso_token);
    send_http(req, [callback = std::move(callback)](int status, std::string, std::string net_err) {
        if (!callback)
            return;
        if (!net_err.empty())
            return callback(false, net_err);
        if (status < 200 || status >= 300)
            return callback(false, "Bitwarden couldn't send the code (HTTP " + std::to_string(status) + ").");
        callback(true, {});
    });
}

void BitwardenProvider::resend_new_device_code(StatusCallback callback)
{
    if (!m_pending_login || now_epoch() - m_pending_login->started > PENDING_LOGIN_TTL_SECONDS) {
        clear_pending_login();
        if (callback)
            callback(false, "Sign in again to get a new code.");
        return;
    }
    auto req = BitwardenProtocol::build_resend_new_device_otp_request(
        m_pending_login->endpoints, m_pending_login->email, m_pending_login->master_password_hash, ensure_device_identifier());
    send_http(req, [callback = std::move(callback)](int status, std::string, std::string net_err) {
        if (!callback)
            return;
        if (!net_err.empty())
            return callback(false, net_err);
        if (status < 200 || status >= 300)
            return callback(false, "Bitwarden couldn't send a new code (HTTP " + std::to_string(status) + ").");
        callback(true, {});
    });
}

void BitwardenProvider::mark_session_expired(std::string message)
{
    m_session_expired = true;
    m_access_token.clear();
    m_access_token_expiry = 0;
    if (!m_refresh_token.empty())
        cleanse_string(m_refresh_token);
    m_refresh_token.clear();
    save_tokens_encrypted();
    m_last_error = std::move(message);
    if (on_changed)
        on_changed();
}

bool BitwardenProvider::enable_biometric_unlock(bool enable)
{
    if (m_state != ProviderState::Unlocked || !m_user_key.is_valid())
        return false;
    if (enable) {
        if (!Keyring::is_available() || !store_user_key_in_keyring(m_user_key))
            return false;
        m_biometric_enabled = true;
    } else {
        delete_user_key_from_keyring();
        m_biometric_enabled = false;
    }
    save_persisted_account_config();
    if (on_changed)
        on_changed();
    return true;
}

void BitwardenProvider::reconnect_with_password(std::string_view master_password, StatusCallback callback)
{
    if (m_state != ProviderState::Unlocked || m_email.empty()) {
        if (callback)
            callback(false, "Unlock Bitwarden first.");
        return;
    }
    auto mk = BitwardenCrypto::derive_master_key(master_password, m_email, m_kdf);
    auto stretched = mk ? BitwardenCrypto::stretch_master_key(mk->span()) : std::nullopt;
    auto mp_hash = mk ? BitwardenCrypto::derive_master_password_hash(mk->span(), master_password) : std::nullopt;
    if (mk)
        mk->clear();
    // Check the password against the vault key first, so a typo gets a clear answer.
    bool fits = stretched && BitwardenCrypto::decrypt_bytes(m_protected_symmetric_key, *stretched).has_value();
    if (!fits || !mp_hash) {
        if (stretched)
            stretched->clear();
        if (mp_hash)
            cleanse_string(*mp_hash);
        if (callback)
            callback(false, "Incorrect Bitwarden master password.");
        return;
    }
    reauthenticate(ReconnectMaterial { std::move(*mp_hash), std::move(*stretched) }, std::move(callback));
}

void BitwardenProvider::reauthenticate(ReconnectMaterial material, StatusCallback callback)
{
    auto& master_password_hash = material.master_password_hash;
    auto master_key = std::make_shared<BitwardenSymmetricKey>(std::move(material.master_key));
    if (m_reauthenticating || m_email.empty()) {
        cleanse_string(master_password_hash);
        master_key->clear();
        if (callback)
            callback(false, m_reauthenticating ? "Already reconnecting to Bitwarden…" : "Bitwarden isn't set up.");
        return;
    }
    m_reauthenticating = true;
    auto remember = remember_token_for(endpoints(), m_email, *master_key);
    auto req = BitwardenProtocol::build_password_token_request(
        endpoints(),
        m_email,
        master_password_hash,
        ensure_device_identifier(),
        "Superbird",
        remember ? std::optional<int>(static_cast<int>(BitwardenTwoFactorProvider::Remember)) : std::nullopt,
        remember ? std::optional<std::string_view>(*remember) : std::nullopt);
    cleanse_string(master_password_hash);

    if (remember)
        cleanse_string(*remember);
    send_http(req, [this, used_remember = remember.has_value(), email = m_email, server = endpoints(), master_key, callback = std::move(callback)](int status, std::string body, std::string net_err) {
        m_reauthenticating = false;
        // Done with the master key whichever way this goes.
        struct ClearKey {
            std::shared_ptr<BitwardenSymmetricKey> key;
            ~ClearKey() { key->clear(); }
        } clear_key { master_key };
        if (email != m_email) {
            // Signed out or into another account meanwhile.
            if (callback)
                callback(false, "Bitwarden's account changed.");
            return;
        }
        if (!net_err.empty()) {
            m_last_error = net_err;
            if (on_changed)
                on_changed();
            if (callback)
                callback(false, net_err);
            return;
        }
        auto tok = BitwardenProtocol::parse_token_response(status, body);
        if (!tok.ok) {
            if (tok.challenge && used_remember && !tok.challenge->is_new_device_verification)
                set_remember_token(server, email, {}, nullptr);
            m_last_error = tok.challenge
                ? "Bitwarden wants a two-step code before it syncs again. Open Passwords setup and sign in."
                : tok.error;
            if (on_changed)
                on_changed();
            if (callback)
                callback(false, m_last_error);
            return;
        }
        m_access_token = tok.access_token;
        m_refresh_token = tok.refresh_token;
        m_access_token_expiry = now_epoch() + tok.expires_in - 60;
        if (!tok.two_factor_remember_token.empty())
            set_remember_token(server, email, tok.two_factor_remember_token, master_key.get());
        m_session_expired = false;
        m_last_error.clear();
        save_tokens_encrypted();
        if (m_state == ProviderState::Unlocked) {
            sync(std::move(callback));
        } else {
            if (on_changed)
                on_changed();
            if (callback)
                callback(true, {});
        }
    });
}

namespace {

size_t curl_write_callback(char* ptr, size_t size, size_t nmemb, void* userdata)
{
    auto* out = static_cast<std::string*>(userdata);
    size_t total = size * nmemb;
    // Cap response size at 32 MiB to prevent unbounded memory use.
    if (out->size() + total > 32u * 1024u * 1024u)
        return 0;
    out->append(ptr, total);
    return total;
}

} // namespace

void BitwardenProvider::send_http(
    BitwardenHttpRequest const& req,
    std::function<void(int status, std::string body, std::string net_error)> callback)
{
    QPointer<BitwardenProvider> guard(this);
    BitwardenHttpRequest req_copy = req;

    std::thread([guard, req_copy = std::move(req_copy), callback = std::move(callback)]() mutable {
        int http_status = 0;
        std::string response_body;
        std::string net_err;

        CURL* curl = curl_easy_init();
        if (!curl) {
            net_err = "Failed to initialize HTTP client.";
        } else {
            curl_easy_setopt(curl, CURLOPT_URL, req_copy.url.c_str());
            curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
            curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
            curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
            curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
            curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
#ifdef CURLSSLOPT_NATIVE_CA
            curl_easy_setopt(curl, CURLOPT_SSL_OPTIONS, CURLSSLOPT_NATIVE_CA);
#endif
            curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_callback);
            curl_easy_setopt(curl, CURLOPT_WRITEDATA, &response_body);

            struct curl_slist* headers = nullptr;
            for (auto const& [k, v] : req_copy.headers) {
                std::string line = k + ": " + v;
                headers = curl_slist_append(headers, line.c_str());
            }
            if (headers)
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);

            if (req_copy.method == "POST") {
                curl_easy_setopt(curl, CURLOPT_POST, 1L);
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req_copy.body.data());
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req_copy.body.size()));
            } else if (req_copy.method == "PUT") {
                curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, "PUT");
                curl_easy_setopt(curl, CURLOPT_POSTFIELDS, req_copy.body.data());
                curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(req_copy.body.size()));
            }

            char errbuf[CURL_ERROR_SIZE] {};
            curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, errbuf);

            CURLcode rc = curl_easy_perform(curl);
            if (rc == CURLE_OK) {
                long code = 0;
                curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &code);
                http_status = static_cast<int>(code);
            } else {
                net_err = errbuf[0] ? std::string(errbuf) : std::string(curl_easy_strerror(rc));
            }

            if (headers)
                curl_slist_free_all(headers);
            curl_easy_cleanup(curl);
        }

        cleanse_string(req_copy.body);
        for (auto& [_, v] : req_copy.headers)
            cleanse_string(v);

        if (!guard)
            return;

        QMetaObject::invokeMethod(
            guard.data(),
            [guard, http_status, body = std::move(response_body), net_err = std::move(net_err), callback = std::move(callback)]() mutable {
                if (!guard || !callback)
                    return;
                callback(http_status, std::move(body), std::move(net_err));
            },
            Qt::QueuedConnection);
    }).detach();
}

void BitwardenProvider::login_with_password(
    BitwardenRegion region,
    std::string_view custom_server_url,
    std::string_view email,
    std::string_view master_password,
    std::optional<int> two_factor_provider,
    std::optional<std::string_view> two_factor_token,
    std::optional<std::string_view> new_device_otp,
    bool enable_biometric,
    bool remember_device,
    BitwardenLoginCallback callback)
{
    auto norm_email = BitwardenCrypto::normalize_email(email);
    if (norm_email.empty() || master_password.empty()) {
        if (callback)
            callback({ false, std::nullopt, "Email and master password are required." });
        return;
    }

    auto endpoints = BitwardenEndpoints::for_region(region, custom_server_url);
    m_state = ProviderState::Unlocking;
    if (on_changed)
        on_changed();

    auto pre_req = BitwardenProtocol::build_prelogin_request(endpoints, norm_email);
    std::string pw_copy(master_password);
    std::string custom_copy(custom_server_url);
    std::optional<std::string> tf_tok = two_factor_token ? std::optional<std::string>(*two_factor_token) : std::nullopt;
    std::optional<std::string> nd_otp = new_device_otp ? std::optional<std::string>(*new_device_otp) : std::nullopt;

    send_http(pre_req, [this, region, custom_copy, norm_email, endpoints, pw_copy, two_factor_provider, tf_tok, nd_otp, enable_biometric, remember_device, callback = std::move(callback)](int status, std::string body, std::string net_err) mutable {
        if (!net_err.empty() || status < 200 || status >= 300) {
            cleanse_string(pw_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = !net_err.empty() ? net_err : ("Prelogin failed (HTTP " + std::to_string(status) + ")");
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        auto kdf = BitwardenProtocol::parse_prelogin_response(body);
        if (!kdf) {
            cleanse_string(pw_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = "Invalid prelogin response from server.";
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        auto mk = BitwardenCrypto::derive_master_key(pw_copy, norm_email, *kdf);
        if (!mk) {
            cleanse_string(pw_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = "Failed to derive Bitwarden master key.";
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        auto mp_hash = BitwardenCrypto::derive_master_password_hash(mk->span(), pw_copy);
        auto stretched = BitwardenCrypto::stretch_master_key(mk->span());
        cleanse_string(pw_copy);
        mk->clear();

        if (!mp_hash || !stretched) {
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = "Failed to compute Bitwarden login hash.";
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        // Keep the login hash while the server waits on a second step, so a code can be (re)sent.
        bool continuing = m_pending_login && m_pending_login->email == norm_email;
        if (m_pending_login)
            cleanse_string(m_pending_login->master_password_hash);
        m_pending_login = PendingLogin { endpoints, norm_email, *mp_hash, now_epoch() };
        if (!continuing)
            m_pending_challenge.reset();
        // An abandoned sign-in doesn't keep the login hash around.
        m_pending_login_timer->start(PENDING_LOGIN_TTL_SECONDS * 1000);

        // A device the account remembers skips two-step login.
        std::optional<int> provider = two_factor_provider;
        std::optional<std::string> token = tf_tok;
        bool used_remember = false;
        if (!provider || !token) {
            if (auto remembered = remember_token_for(endpoints, norm_email, *stretched)) {
                provider = static_cast<int>(BitwardenTwoFactorProvider::Remember);
                token = std::move(*remembered);
                used_remember = true;
            }
        }

        auto tok_req = BitwardenProtocol::build_password_token_request(
            endpoints,
            norm_email,
            *mp_hash,
            ensure_device_identifier(),
            "Superbird",
            provider,
            token ? std::optional<std::string_view>(*token) : std::nullopt,
            nd_otp ? std::optional<std::string_view>(*nd_otp) : std::nullopt,
            remember_device);
        cleanse_string(*mp_hash);
        if (token)
            cleanse_string(*token);

        auto stretched_ptr = std::make_shared<BitwardenSymmetricKey>(std::move(*stretched));
        send_http(tok_req, [this, region, custom_copy, norm_email, endpoints, kdf = *kdf, stretched_ptr, enable_biometric, used_remember, callback = std::move(callback)](int tstatus, std::string tbody, std::string tnet_err) mutable {
            if (!tnet_err.empty()) {
                stretched_ptr->clear();
                m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
                m_last_error = tnet_err;
                if (on_changed)
                    on_changed();
                if (callback)
                    callback({ false, std::nullopt, m_last_error });
                return;
            }

            auto tok = BitwardenProtocol::parse_token_response(tstatus, tbody);
            if (!tok.ok) {
                stretched_ptr->clear();
                if (tok.challenge) {
                    // An expired remember token comes back as a plain two-step challenge.
                    if (used_remember && !tok.challenge->is_new_device_verification)
                        set_remember_token(endpoints, norm_email, {}, nullptr);
                    m_pending_challenge = tok.challenge;
                } else if (!m_pending_challenge) {
                    // Wrong password and the like: nothing to continue. A wrong code keeps the
                    // pending sign-in so the user can try another code or method.
                    clear_pending_login();
                }
                // Signing in again from setup shouldn't lock an account that's already unlocked.
                if (m_state == ProviderState::Unlocking)
                    m_state = m_user_key.is_valid() ? ProviderState::Unlocked : (is_configured() ? ProviderState::Locked : ProviderState::Unconfigured);
                m_last_error = tok.error;
                if (on_changed)
                    on_changed();
                if (callback)
                    callback({ false, tok.challenge ? tok.challenge : m_pending_challenge, tok.error });
                return;
            }

            auto user_key_bytes = BitwardenCrypto::decrypt_bytes(tok.protected_symmetric_key, *stretched_ptr);
            if (user_key_bytes && !tok.two_factor_remember_token.empty())
                set_remember_token(endpoints, norm_email, tok.two_factor_remember_token, stretched_ptr.get());
            stretched_ptr->clear();
            auto user_key = user_key_bytes ? BitwardenSymmetricKey::from_bytes(user_key_bytes->span()) : std::nullopt;
            if (!user_key) {
                m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
                m_last_error = "Failed to unwrap Bitwarden vault key.";
                if (on_changed)
                    on_changed();
                if (callback)
                    callback({ false, std::nullopt, m_last_error });
                return;
            }

            m_region = region;
            m_custom_server_url = custom_copy;
            m_email = norm_email;
            m_kdf = kdf;
            m_protected_symmetric_key = tok.protected_symmetric_key;
            if (!tok.private_key.empty())
                m_encrypted_private_key = tok.private_key;
            m_user_key = std::move(*user_key);
            m_access_token = tok.access_token;
            m_refresh_token = tok.refresh_token;
            m_access_token_expiry = now_epoch() + tok.expires_in - 60;
            m_session_expired = false;
            clear_pending_login();

            if (enable_biometric && Keyring::is_available()) {
                m_biometric_enabled = store_user_key_in_keyring(m_user_key);
            } else {
                delete_user_key_from_keyring();
                m_biometric_enabled = false;
            }

            save_persisted_account_config();
            save_tokens_encrypted();

            m_state = ProviderState::Syncing;
            m_last_error.clear();
            if (on_changed)
                on_changed();

            sync([this, callback = std::move(callback)](bool sync_ok, std::string sync_err) {
                if (sync_ok)
                    m_periodic_sync_timer->start();
                if (callback)
                    callback({ sync_ok, std::nullopt, sync_err });
            });
        });
    });
}

void BitwardenProvider::login_with_api_key(
    BitwardenRegion region,
    std::string_view custom_server_url,
    std::string_view email,
    std::string_view client_id,
    std::string_view client_secret,
    std::string_view master_password,
    bool enable_biometric,
    BitwardenLoginCallback callback)
{
    auto norm_email = BitwardenCrypto::normalize_email(email);
    if (norm_email.empty() || client_id.empty() || client_secret.empty() || master_password.empty()) {
        if (callback)
            callback({ false, std::nullopt, "Email, Client ID, Client Secret, and Master Password are required." });
        return;
    }

    auto endpoints = BitwardenEndpoints::for_region(region, custom_server_url);
    m_state = ProviderState::Unlocking;
    if (on_changed)
        on_changed();

    auto req = BitwardenProtocol::build_api_key_token_request(endpoints, client_id, client_secret, ensure_device_identifier(), "Superbird");
    std::string custom_copy(custom_server_url);
    std::string cid_copy(client_id);
    std::string csec_copy(client_secret);
    std::string pw_copy(master_password);

    send_http(req, [this, region, custom_copy, norm_email, cid_copy, csec_copy, pw_copy, enable_biometric, callback = std::move(callback)](int status, std::string body, std::string net_err) mutable {
        if (!net_err.empty()) {
            cleanse_string(pw_copy);
            cleanse_string(csec_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = net_err;
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        auto tok = BitwardenProtocol::parse_token_response(status, body);
        if (!tok.ok) {
            cleanse_string(pw_copy);
            cleanse_string(csec_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = tok.error;
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, tok.error });
            return;
        }

        auto mk = BitwardenCrypto::derive_master_key(pw_copy, norm_email, tok.kdf);
        cleanse_string(pw_copy);
        auto stretched = mk ? BitwardenCrypto::stretch_master_key(mk->span()) : std::nullopt;
        if (mk)
            mk->clear();
        auto user_key_bytes = (stretched && !tok.protected_symmetric_key.empty())
            ? BitwardenCrypto::decrypt_bytes(tok.protected_symmetric_key, *stretched)
            : std::nullopt;
        if (stretched)
            stretched->clear();
        auto user_key = user_key_bytes ? BitwardenSymmetricKey::from_bytes(user_key_bytes->span()) : std::nullopt;

        if (!user_key) {
            cleanse_string(csec_copy);
            m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
            m_last_error = "API key succeeded, but master password failed to unlock vault key.";
            if (on_changed)
                on_changed();
            if (callback)
                callback({ false, std::nullopt, m_last_error });
            return;
        }

        m_region = region;
        m_custom_server_url = custom_copy;
        m_email = norm_email;
        m_kdf = tok.kdf;
        m_protected_symmetric_key = tok.protected_symmetric_key;
        if (!tok.private_key.empty())
            m_encrypted_private_key = tok.private_key;
        m_user_key = std::move(*user_key);
        m_access_token = tok.access_token;
        m_access_token_expiry = now_epoch() + tok.expires_in - 60;
        m_api_client_id = cid_copy;
        m_api_client_secret = csec_copy;
        cleanse_string(csec_copy);
        m_session_expired = false;
        clear_pending_login();

        if (enable_biometric && Keyring::is_available()) {
            m_biometric_enabled = store_user_key_in_keyring(m_user_key);
        } else {
            delete_user_key_from_keyring();
            m_biometric_enabled = false;
        }

        save_persisted_account_config();
        save_tokens_encrypted();

        m_state = ProviderState::Syncing;
        m_last_error.clear();
        if (on_changed)
            on_changed();

        sync([this, callback = std::move(callback)](bool sync_ok, std::string sync_err) {
            if (sync_ok)
                m_periodic_sync_timer->start();
            if (callback)
                callback({ sync_ok, std::nullopt, sync_err });
        });
    });
}

void BitwardenProvider::unlock(UnlockRequest const& request, StatusCallback callback)
{
    if (!is_configured()) {
        m_state = ProviderState::Unconfigured;
        if (callback)
            callback(false, "Bitwarden account is not configured.");
        return;
    }

    auto finish_unlock = [this, callback = std::move(callback)](BitwardenSymmetricKey key) {
        m_user_key = std::move(key);
        load_tokens_encrypted();
        if (m_refresh_token.empty() && (m_api_client_id.empty() || m_api_client_secret.empty()))
            m_session_expired = true;
        m_org_keys = BitwardenProtocol::unwrap_organization_keys(m_encrypted_private_key, m_encrypted_org_keys, m_user_key);
        decrypt_cached_ciphers();
        m_state = ProviderState::Unlocked;
        m_last_error.clear();
        m_periodic_sync_timer->start();
        if (on_changed)
            on_changed();
        if (callback)
            callback(true, {});
        // Pick up remote changes in the background; the offline cache is already unlocked. After a
        // master password unlock, that same password signs in again if the server session ended,
        // whether that's known now or only once the first refresh is turned down.
        if (m_session_expired) {
            m_last_error = SESSION_EXPIRED_MESSAGE;
            if (m_reconnect) {
                auto material = std::move(*m_reconnect);
                m_reconnect.reset();
                reauthenticate(std::move(material));
            }
            return;
        }
        sync([this](bool, std::string) {
            if (m_session_expired && m_reconnect && m_state == ProviderState::Unlocked) {
                auto material = std::move(*m_reconnect);
                m_reconnect.reset();
                reauthenticate(std::move(material));
                return;
            }
            clear_reconnect_material();
        });
    };

    if (request.method == UnlockMethod::Biometric) {
        auto account = keyring_account();
        if (!account) {
            m_last_error = "Touch ID / Keyring unlock isn't available for this profile.";
            if (callback)
                callback(false, m_last_error);
            return;
        }
        // Prefer this profile's own item; fall back to the pre-scoping bare-email item only if
        // this profile has none yet, and only use it once it's proven to fit this account.
        bool from_legacy = !Keyring::has_secret(KEYRING_SERVICE, *account)
            && Keyring::has_secret(KEYRING_SERVICE, m_email);

        m_state = ProviderState::Unlocking;
        if (on_changed)
            on_changed();
        Keyring::load_secret_async(
            KEYRING_SERVICE,
            from_legacy ? m_email : *account,
            "Unlock Bitwarden (" + m_email + ")",
            [this, from_legacy, finish_unlock = std::move(finish_unlock), callback](std::optional<SecureBytes> secret, std::string error) mutable {
                auto key = secret ? BitwardenSymmetricKey::from_bytes(secret->span()) : std::nullopt;
                if (!key || !key_fits_account(*key, from_legacy)) {
                    m_state = ProviderState::Locked;
                    if (key)
                        m_last_error = "The Touch ID / Keyring key doesn't match this Bitwarden account. "
                                       "Unlock with your master password once to turn it back on.";
                    else
                        m_last_error = error.empty() ? "Biometric unlock failed." : error;
                    if (on_changed)
                        on_changed();
                    if (callback)
                        callback(false, m_last_error);
                    return;
                }
                if (from_legacy && store_user_key_in_keyring(*key))
                    Keyring::delete_secret(KEYRING_SERVICE, m_email);
                finish_unlock(std::move(*key));
            });
        return;
    }

    auto mk = BitwardenCrypto::derive_master_key(request.master_password, m_email, m_kdf);
    auto stretched = mk ? BitwardenCrypto::stretch_master_key(mk->span()) : std::nullopt;
    // Kept in case the server session ended: the password then signs in again in the background.
    auto mp_hash = mk ? BitwardenCrypto::derive_master_password_hash(mk->span(), request.master_password) : std::nullopt;
    if (mk)
        mk->clear();
    auto raw_key = stretched ? BitwardenCrypto::decrypt_bytes(m_protected_symmetric_key, *stretched) : std::nullopt;
    auto user_key = raw_key ? BitwardenSymmetricKey::from_bytes(raw_key->span()) : std::nullopt;
    if (!user_key || !mp_hash) {
        if (stretched)
            stretched->clear();
        if (mp_hash)
            cleanse_string(*mp_hash);
        m_state = ProviderState::Locked;
        m_last_error = "Incorrect Bitwarden master password.";
        if (on_changed)
            on_changed();
        if (callback)
            callback(false, m_last_error);
        return;
    }

    // The master password proves the key, so (re)write this profile's keyring item here. Always
    // overwrite: an existing item may hold a stale key, which would otherwise keep Touch ID failing.
    if (m_biometric_enabled && Keyring::is_available())
        store_user_key_in_keyring(*user_key);

    clear_reconnect_material();
    m_reconnect = ReconnectMaterial { std::move(*mp_hash), std::move(*stretched) };
    finish_unlock(std::move(*user_key));
}

void BitwardenProvider::lock()
{
    m_periodic_sync_timer->stop();
    clear_pending_login();
    clear_reconnect_material();
    clear_decrypted_memory();
    m_state = is_configured() ? ProviderState::Locked : ProviderState::Unconfigured;
    m_last_error.clear();
    if (on_changed)
        on_changed();
}

void BitwardenProvider::sign_out()
{
    m_periodic_sync_timer->stop();
    if (!m_email.empty()) {
        delete_user_key_from_keyring();
        m_store.clear_bitwarden_ciphers(m_email);
    }
    m_store.delete_namespace(STORE_NS);
    clear_decrypted_memory();
    m_email.clear();
    m_custom_server_url.clear();
    m_protected_symmetric_key.clear();
    m_encrypted_private_key.clear();
    m_encrypted_org_keys.clear();
    m_biometric_enabled = false;
    m_last_sync_time = 0;
    m_session_expired = false;
    clear_pending_login();
    clear_reconnect_material();
    m_state = ProviderState::Unconfigured;
    m_last_error.clear();
    if (on_changed)
        on_changed();
}

void BitwardenProvider::ensure_valid_access_token(std::function<void(bool ok, std::string error)> callback)
{
    if (!m_access_token.empty() && now_epoch() < m_access_token_expiry) {
        if (callback)
            callback(true, {});
        return;
    }
    if (m_session_expired) {
        if (callback)
            callback(false, std::string(SESSION_EXPIRED_MESSAGE));
        return;
    }

    // A periodic sync and a save can both find the token stale; one refresh serves both.
    m_token_waiters.push_back(std::move(callback));
    if (m_token_waiters.size() > 1)
        return;

    auto finish = [this](bool ok, std::string error) {
        auto waiters = std::move(m_token_waiters);
        m_token_waiters.clear();
        for (auto& waiter : waiters) {
            if (waiter)
                waiter(ok, error);
        }
    };

    std::optional<BitwardenHttpRequest> req;
    bool using_api_key = false;
    if (!m_refresh_token.empty()) {
        req = BitwardenProtocol::build_refresh_token_request(endpoints(), m_refresh_token);
    } else if (!m_api_client_id.empty() && !m_api_client_secret.empty()) {
        req = BitwardenProtocol::build_api_key_token_request(endpoints(), m_api_client_id, m_api_client_secret, ensure_device_identifier(), "Superbird");
        using_api_key = true;
    }

    if (!req) {
        m_session_expired = true;
        finish(false, std::string(SESSION_EXPIRED_MESSAGE));
        return;
    }

    send_http(*req, [this, using_api_key, finish = std::move(finish)](int status, std::string body, std::string net_err) {
        m_token_renewal_was_unreachable = !net_err.empty();
        if (!net_err.empty()) {
            finish(false, net_err);
            return;
        }
        auto tok = BitwardenProtocol::parse_token_response(status, body);
        if (!tok.ok) {
            // Offline or a server error keeps the session; a rejected credential ends it.
            if (tok.credentials_rejected) {
                if (using_api_key) {
                    cleanse_string(m_api_client_secret);
                    m_api_client_id.clear();
                    m_api_client_secret.clear();
                }
                mark_session_expired(std::string(SESSION_EXPIRED_MESSAGE));
                finish(false, std::string(SESSION_EXPIRED_MESSAGE));
                return;
            }
            finish(false, tok.error);
            return;
        }
        m_access_token = tok.access_token;
        if (!tok.refresh_token.empty())
            m_refresh_token = tok.refresh_token;
        m_access_token_expiry = now_epoch() + tok.expires_in - 60;
        save_tokens_encrypted();
        finish(true, {});
    });
}

void BitwardenProvider::sync(StatusCallback callback)
{
    if (!m_user_key.is_valid()) {
        if (callback)
            callback(false, "Bitwarden vault is locked.");
        return;
    }

    ensure_valid_access_token([this, callback = std::move(callback)](bool ok, std::string err) {
        if (!ok) {
            m_state = ProviderState::Unlocked;
            m_last_error = err;
            if (on_changed)
                on_changed();
            if (callback)
                callback(false, err);
            return;
        }

        auto endpoints = BitwardenEndpoints::for_region(m_region, m_custom_server_url);
        auto req = BitwardenProtocol::build_sync_request(endpoints, m_access_token);
        send_http(req, [this, callback = std::move(callback)](int status, std::string body, std::string net_err) {
            if (!net_err.empty()) {
                m_state = ProviderState::Unlocked;
                m_last_error = net_err;
                if (on_changed)
                    on_changed();
                if (callback)
                    callback(false, net_err);
                return;
            }
            auto parsed = BitwardenProtocol::parse_sync_response(status, body);
            if (!parsed.ok) {
                m_state = ProviderState::Unlocked;
                m_last_error = parsed.error;
                if (on_changed)
                    on_changed();
                if (callback)
                    callback(false, parsed.error);
                return;
            }

            apply_sync_result(parsed);
            m_state = ProviderState::Unlocked;
            m_last_error.clear();
            if (on_changed)
                on_changed();
            if (callback)
                callback(true, {});
        });
    });
}

void BitwardenProvider::apply_sync_result(BitwardenSyncResult const& sync_result)
{
    if (!sync_result.protected_symmetric_key.empty())
        m_protected_symmetric_key = sync_result.protected_symmetric_key;
    if (!sync_result.encrypted_private_key.empty())
        m_encrypted_private_key = sync_result.encrypted_private_key;
    if (!sync_result.encrypted_org_keys.empty())
        m_encrypted_org_keys = sync_result.encrypted_org_keys;
    m_last_sync_time = now_epoch();
    save_persisted_account_config();

    m_org_keys = BitwardenProtocol::unwrap_organization_keys(m_encrypted_private_key, m_encrypted_org_keys, m_user_key);

    std::vector<StoredBitwardenCipherRow> rows;
    rows.reserve(sync_result.ciphers.size());
    for (auto const& c : sync_result.ciphers) {
        rows.push_back({
            .account_id = m_email,
            .cipher_id = c.id,
            .organization_id = c.organization_id,
            .raw_json = serialize_raw_cipher(c),
        });
    }
    m_store.replace_bitwarden_ciphers(m_email, rows);
    decrypt_cached_ciphers();
}

void BitwardenProvider::decrypt_cached_ciphers()
{
    for (auto& [_, entry] : m_logins) {
        cleanse_string(entry.secret.password);
        if (entry.secret.totp_uri)
            cleanse_string(*entry.secret.totp_uri);
    }
    m_logins.clear();
    m_raw_ciphers.clear();
    clear_passkeys();

    if (!m_user_key.is_valid())
        return;

    auto rows = m_store.load_bitwarden_ciphers(m_email);
    for (auto const& row : rows) {
        auto raw = deserialize_raw_cipher(row.raw_json);
        if (!raw)
            continue;
        auto dec = BitwardenProtocol::decrypt_cipher(*raw, m_user_key, m_org_keys, m_email);
        if (dec)
            m_logins.emplace(dec->summary.id, std::move(*dec));
        for (auto& passkey : BitwardenProtocol::decrypt_passkeys(*raw, m_user_key, m_org_keys))
            m_passkeys.push_back(std::move(passkey));
        m_raw_ciphers.emplace(raw->id, std::move(*raw));
    }
}

void BitwardenProvider::remember_cipher(BitwardenRawCipher const& raw)
{
    m_store.upsert_bitwarden_cipher({
        .account_id = m_email,
        .cipher_id = raw.id,
        .organization_id = raw.organization_id,
        .raw_json = serialize_raw_cipher(raw),
    });
    m_raw_ciphers[raw.id] = raw;
    std::erase_if(m_passkeys, [&](BitwardenPasskey& passkey) {
        if (passkey.cipher_id != raw.id)
            return false;
        passkey.cleanse();
        return true;
    });
    for (auto& passkey : BitwardenProtocol::decrypt_passkeys(raw, m_user_key, m_org_keys))
        m_passkeys.push_back(std::move(passkey));
}

void BitwardenProvider::clear_passkeys()
{
    for (auto& passkey : m_passkeys)
        passkey.cleanse();
    m_passkeys.clear();
}

std::vector<BitwardenPasskey> BitwardenProvider::passkeys() const
{
    if (m_state != ProviderState::Unlocked)
        return {};
    return m_passkeys;
}

std::optional<std::string> BitwardenProvider::login_for_new_passkey(BitwardenPasskey const& passkey) const
{
    // The one login of the site with the same user name and no passkey yet. With none or several, the passkey gets
    // a login of its own, so that no existing passkey is replaced and no guess is made.
    auto site_url = "https://" + passkey.rp_id + "/";
    std::optional<std::string> found;
    for (auto const& [id, login] : m_logins) {
        if (!login.organization_id.empty() || login.secret.username != passkey.user_name)
            continue;
        if (!UriMatcher::match_credential(site_url, login.summary).matched)
            continue;
        // NB: Counted in the server's copy, so that a passkey Superbird cannot read counts too.
        auto raw_it = m_raw_ciphers.find(id);
        if (raw_it == m_raw_ciphers.end() || BitwardenProtocol::stored_passkey_count(raw_it->second) > 0)
            continue;
        if (found.has_value())
            return std::nullopt;
        found = id;
    }
    return found;
}

// NB: A token that could not be renewed is a session that ended, a server that could not be reached, or a server
//     that answered with an error.
BitwardenProvider::PasskeyWriteFailure BitwardenProvider::token_failure(std::string const& error) const
{
    if (error == SESSION_EXPIRED_MESSAGE)
        return PasskeyWriteFailure::SessionEnded;
    return m_token_renewal_was_unreachable ? PasskeyWriteFailure::Unreachable : PasskeyWriteFailure::Refused;
}

void BitwardenProvider::save_passkey(BitwardenPasskey const& passkey, PasskeyWriteCallback callback)
{
    if (m_state != ProviderState::Unlocked || !m_user_key.is_valid()) {
        if (callback)
            callback(false, PasskeyWriteFailure::VaultLocked, "Bitwarden vault is locked.");
        return;
    }
    auto target = login_for_new_passkey(passkey);
    auto copy = passkey;
    ensure_valid_access_token([this, target = std::move(target), copy = std::move(copy), callback = std::move(callback)](bool ok, std::string err) mutable {
        if (!ok) {
            copy.cleanse();
            if (callback)
                callback(false, token_failure(err), err);
            return;
        }
        auto endpoints = BitwardenEndpoints::for_region(m_region, m_custom_server_url);
        std::optional<BitwardenHttpRequest> req;
        if (target.has_value()) {
            auto raw_it = m_raw_ciphers.find(*target);
            if (raw_it != m_raw_ciphers.end() && !raw_it->second.raw_json.empty()) {
                BitwardenCipherEdit edit;
                edit.set_passkey = copy;
                req = BitwardenProtocol::build_edit_cipher_request(endpoints, m_access_token, raw_it->second, edit, m_user_key, m_org_keys);
                edit.set_passkey->cleanse();
            }
        }
        if (!req)
            req = BitwardenProtocol::build_create_passkey_cipher_request(endpoints, m_access_token, copy, m_user_key);
        auto credential_id = copy.credential_id;
        copy.cleanse();
        if (!req) {
            if (callback)
                callback(false, PasskeyWriteFailure::Other, "Failed to encrypt the passkey for Bitwarden.");
            return;
        }
        send_cipher_write(*req, std::move(callback), std::move(credential_id), true);
    });
}

void BitwardenProvider::remove_passkey(std::vector<uint8_t> const& credential_id, PasskeyWriteCallback callback)
{
    if (m_state != ProviderState::Unlocked || !m_user_key.is_valid()) {
        if (callback)
            callback(false, PasskeyWriteFailure::VaultLocked, "Bitwarden vault is locked.");
        return;
    }
    auto it = std::find_if(m_passkeys.begin(), m_passkeys.end(), [&](auto const& passkey) { return passkey.credential_id == credential_id; });
    if (it == m_passkeys.end()) {
        if (callback)
            callback(true, PasskeyWriteFailure::None, {});
        return;
    }
    auto cipher_id = it->cipher_id;
    ensure_valid_access_token([this, cipher_id = std::move(cipher_id), credential_id, callback = std::move(callback)](bool ok, std::string err) {
        if (!ok) {
            if (callback)
                callback(false, token_failure(err), err);
            return;
        }
        auto raw_it = m_raw_ciphers.find(cipher_id);
        if (raw_it == m_raw_ciphers.end() || raw_it->second.raw_json.empty()) {
            if (callback)
                callback(false, PasskeyWriteFailure::Other, "Bitwarden login not found.");
            return;
        }
        BitwardenCipherEdit edit;
        edit.remove_passkey_id = credential_id;
        auto endpoints = BitwardenEndpoints::for_region(m_region, m_custom_server_url);
        auto req = BitwardenProtocol::build_edit_cipher_request(endpoints, m_access_token, raw_it->second, edit, m_user_key, m_org_keys);
        if (!req) {
            if (callback)
                callback(false, PasskeyWriteFailure::Other, "Failed to encrypt the Bitwarden login.");
            return;
        }
        send_cipher_write(*req, std::move(callback), credential_id, false);
    });
}

void BitwardenProvider::send_cipher_write(BitwardenHttpRequest const& req, PasskeyWriteCallback callback, std::vector<uint8_t> credential_id, bool expect_passkey)
{
    send_http(req, [this, callback = std::move(callback), credential_id = std::move(credential_id), expect_passkey](int status, std::string body, std::string net_err) {
        if (!net_err.empty()) {
            if (callback)
                callback(false, PasskeyWriteFailure::Unreachable, net_err);
            return;
        }
        auto raw = BitwardenProtocol::parse_single_cipher_response(status, body);
        if (!raw) {
            if (callback)
                callback(false, PasskeyWriteFailure::Refused, "Bitwarden rejected the change (HTTP " + std::to_string(status) + ").");
            return;
        }
        remember_cipher(*raw);
        if (auto dec = BitwardenProtocol::decrypt_cipher(*raw, m_user_key, m_org_keys, m_email))
            m_logins[dec->summary.id] = std::move(*dec);
        if (on_changed)
            on_changed();
        // NB: The server answers with what it kept. A write it ignored is a failed write. A vault that was locked
        //     meanwhile cannot read the answer, so the server's word for it stands.
        if (m_state != ProviderState::Unlocked || !m_user_key.is_valid()) {
            if (callback)
                callback(true, PasskeyWriteFailure::None, {});
            return;
        }
        bool has_passkey = std::any_of(m_passkeys.begin(), m_passkeys.end(), [&](auto const& passkey) { return passkey.credential_id == credential_id; });
        if (has_passkey != expect_passkey) {
            if (callback)
                callback(false, PasskeyWriteFailure::NotApplied, expect_passkey ? "Bitwarden did not keep the passkey." : "Bitwarden kept the passkey.");
            return;
        }
        if (callback)
            callback(true, PasskeyWriteFailure::None, {});
    });
}

std::vector<CredentialSummary> BitwardenProvider::all_credentials() const
{
    std::vector<CredentialSummary> out;
    if (m_state != ProviderState::Unlocked)
        return out;
    out.reserve(m_logins.size());
    for (auto const& [_, l] : m_logins)
        out.push_back(l.summary);
    return out;
}

std::vector<CredentialSummary> BitwardenProvider::match_for_url(std::string_view url) const
{
    if (m_state != ProviderState::Unlocked)
        return {};
    return UriMatcher::filter_and_rank(url, all_credentials());
}

std::vector<CredentialSummary> BitwardenProvider::search(std::string_view query) const
{
    if (m_state != ProviderState::Unlocked)
        return {};
    return UriMatcher::search(query, all_credentials());
}

void BitwardenProvider::reveal_secret(std::string_view id, SecretCallback callback)
{
    if (!callback)
        return;
    if (m_state != ProviderState::Unlocked) {
        callback(std::nullopt, "Bitwarden vault is locked.");
        return;
    }
    auto it = m_logins.find(std::string(id));
    if (it == m_logins.end()) {
        callback(std::nullopt, "Bitwarden item not found.");
        return;
    }
    callback(it->second.secret, {});
}

void BitwardenProvider::create_login(NewLogin const& login, WriteCallback callback)
{
    if (m_state != ProviderState::Unlocked || !m_user_key.is_valid()) {
        if (callback)
            callback(std::nullopt, "Bitwarden vault is locked.");
        return;
    }

    auto login_copy = login;
    ensure_valid_access_token([this, login_copy = std::move(login_copy), callback = std::move(callback)](bool ok, std::string err) {
        if (!ok) {
            if (callback)
                callback(std::nullopt, err);
            return;
        }
        auto endpoints = BitwardenEndpoints::for_region(m_region, m_custom_server_url);
        auto req = BitwardenProtocol::build_create_cipher_request(endpoints, m_access_token, login_copy, m_user_key);
        if (!req) {
            if (callback)
                callback(std::nullopt, "Failed to encrypt Bitwarden login.");
            return;
        }
        send_http(*req, [this, callback = std::move(callback)](int status, std::string body, std::string net_err) {
            if (!net_err.empty()) {
                if (callback)
                    callback(std::nullopt, net_err);
                return;
            }
            auto raw = BitwardenProtocol::parse_single_cipher_response(status, body);
            if (!raw) {
                if (callback)
                    callback(std::nullopt, "Bitwarden rejected creating login (HTTP " + std::to_string(status) + ").");
                return;
            }
            remember_cipher(*raw);
            auto dec = BitwardenProtocol::decrypt_cipher(*raw, m_user_key, m_org_keys, m_email);
            if (!dec) {
                if (callback)
                    callback(std::nullopt, "Saved remotely, but failed to decrypt response.");
                return;
            }
            auto summary = dec->summary;
            m_logins[summary.id] = std::move(*dec);
            if (on_changed)
                on_changed();
            if (callback)
                callback(std::move(summary), {});
        });
    });
}

void BitwardenProvider::update_login(std::string_view id, UpdatedLogin const& update, WriteCallback callback)
{
    if (m_state != ProviderState::Unlocked || !m_user_key.is_valid()) {
        if (callback)
            callback(std::nullopt, "Bitwarden vault is locked.");
        return;
    }

    auto it = m_logins.find(std::string(id));
    if (it == m_logins.end()) {
        if (callback)
            callback(std::nullopt, "Bitwarden login not found.");
        return;
    }

    NewLogin merged;
    merged.name = update.name.value_or(it->second.summary.name);
    merged.username = update.username.value_or(it->second.secret.username);
    merged.password = update.password.value_or(it->second.secret.password);
    merged.uris = update.uris.value_or(it->second.summary.uris);
    merged.totp_uri = update.totp_uri.has_value() ? update.totp_uri : it->second.secret.totp_uri;
    merged.notes = update.notes.has_value() ? update.notes : it->second.secret.notes;
    merged.favorite = update.favorite.value_or(it->second.summary.favorite);

    std::string id_str(id);
    ensure_valid_access_token([this, id_str = std::move(id_str), merged = std::move(merged), callback = std::move(callback)](bool ok, std::string err) {
        if (!ok) {
            if (callback)
                callback(std::nullopt, err);
            return;
        }
        auto raw_it = m_raw_ciphers.find(id_str);
        if (raw_it == m_raw_ciphers.end() || raw_it->second.raw_json.empty()) {
            // A cache from before Superbird kept the server's copy of each cipher. Writing without it would drop
            // what Superbird does not model, such as the folder and passkeys, so sync first.
            sync({});
            if (callback)
                callback(std::nullopt, "Bitwarden is still syncing this login. Try again in a moment.");
            return;
        }
        auto endpoints = BitwardenEndpoints::for_region(m_region, m_custom_server_url);
        BitwardenCipherEdit edit;
        edit.login = merged;
        auto req = BitwardenProtocol::build_edit_cipher_request(endpoints, m_access_token, raw_it->second, edit, m_user_key, m_org_keys);
        if (!req) {
            if (callback)
                callback(std::nullopt, "Failed to encrypt updated Bitwarden login.");
            return;
        }
        send_http(*req, [this, callback = std::move(callback)](int status, std::string body, std::string net_err) {
            if (!net_err.empty()) {
                if (callback)
                    callback(std::nullopt, net_err);
                return;
            }
            auto raw = BitwardenProtocol::parse_single_cipher_response(status, body);
            if (!raw) {
                if (callback)
                    callback(std::nullopt, "Bitwarden rejected updating login (HTTP " + std::to_string(status) + ").");
                return;
            }
            remember_cipher(*raw);
            auto dec = BitwardenProtocol::decrypt_cipher(*raw, m_user_key, m_org_keys, m_email);
            if (!dec) {
                if (callback)
                    callback(std::nullopt, "Updated remotely, but failed to decrypt response.");
                return;
            }
            auto summary = dec->summary;
            m_logins[summary.id] = std::move(*dec);
            if (on_changed)
                on_changed();
            if (callback)
                callback(std::move(summary), {});
        });
    });
}

void BitwardenProvider::clear_decrypted_memory()
{
    m_user_key.clear();
    for (auto& [_, k] : m_org_keys)
        k.clear();
    m_org_keys.clear();
    cleanse_string(m_access_token);
    cleanse_string(m_refresh_token);
    cleanse_string(m_api_client_id);
    cleanse_string(m_api_client_secret);
    m_access_token_expiry = 0;

    for (auto& [_, entry] : m_logins) {
        cleanse_string(entry.secret.password);
        cleanse_string(entry.secret.username);
        if (entry.secret.totp_uri)
            cleanse_string(*entry.secret.totp_uri);
        if (entry.secret.notes)
            cleanse_string(*entry.secret.notes);
    }
    m_logins.clear();
    m_raw_ciphers.clear();
    clear_passkeys();
}

std::string BitwardenProvider::serialize_raw_cipher(BitwardenRawCipher const& c)
{
    QJsonObject obj;
    obj["id"] = to_qstr(c.id);
    obj["organizationId"] = to_qstr(c.organization_id);
    obj["type"] = c.type;
    obj["key"] = to_qstr(c.encrypted_key);
    obj["name"] = to_qstr(c.encrypted_name);
    obj["notes"] = to_qstr(c.encrypted_notes);
    obj["favorite"] = c.favorite;

    QJsonObject login;
    login["username"] = to_qstr(c.encrypted_username);
    login["password"] = to_qstr(c.encrypted_password);
    login["totp"] = to_qstr(c.encrypted_totp);
    QJsonArray uris;
    for (auto const& u : c.uris) {
        QJsonObject uo;
        uo["uri"] = to_qstr(u.encrypted_uri);
        uo["match"] = static_cast<int>(u.match_type);
        uris.append(uo);
    }
    login["uris"] = uris;
    obj["login"] = login;
    obj["server"] = to_qstr(c.raw_json);
    return QJsonDocument(obj).toJson(QJsonDocument::Compact).toStdString();
}

std::optional<BitwardenRawCipher> BitwardenProvider::deserialize_raw_cipher(std::string_view json)
{
    auto doc = QJsonDocument::fromJson(QByteArray(json.data(), static_cast<qsizetype>(json.size())));
    if (!doc.isObject())
        return std::nullopt;
    auto obj = doc.object();
    BitwardenRawCipher c;
    c.id = from_qstr(obj["id"].toString());
    if (c.id.empty())
        return std::nullopt;
    c.organization_id = from_qstr(obj["organizationId"].toString());
    c.type = obj["type"].toInt(1);
    c.encrypted_key = from_qstr(obj["key"].toString());
    c.encrypted_name = from_qstr(obj["name"].toString());
    c.encrypted_notes = from_qstr(obj["notes"].toString());
    c.favorite = obj["favorite"].toBool(false);
    c.raw_json = from_qstr(obj["server"].toString());

    auto login = obj["login"].toObject();
    c.encrypted_username = from_qstr(login["username"].toString());
    c.encrypted_password = from_qstr(login["password"].toString());
    c.encrypted_totp = from_qstr(login["totp"].toString());
    for (auto const& val : login["uris"].toArray()) {
        auto uo = val.toObject();
        auto uri = from_qstr(uo["uri"].toString());
        if (uri.empty())
            continue;
        int m = uo["match"].toInt(0);
        c.uris.push_back({ std::move(uri), (m >= 0 && m <= 5) ? static_cast<UriMatchType>(m) : UriMatchType::BaseDomain });
    }
    return c;
}

}
