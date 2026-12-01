/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenProtocol.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/MiniJson.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <map>
#include <variant>

#include <openssl/sha.h>

namespace Superbird::Passwords {

namespace {

using BwJson = MiniJson::Value;

std::string trim_trailing_slash(std::string_view url)
{
    while (!url.empty() && url.back() == '/')
        url.remove_suffix(1);
    return std::string(url);
}

std::string serialize_json(BwJson const& node);

BitwardenRawCipher parse_cipher_node(BwJson const& obj)
{
    BitwardenRawCipher c;
    c.raw_json = serialize_json(obj);
    c.id = obj.get_string_ci("id");
    c.organization_id = obj.get_string_ci("organizationId");
    c.type = static_cast<int>(obj.get_int_ci("type").value_or(1));
    c.encrypted_key = obj.get_string_ci("key");
    c.encrypted_name = obj.get_string_ci("name");
    c.encrypted_notes = obj.get_string_ci("notes");
    c.favorite = obj.get_bool_ci("favorite", false);
    if (auto const* del = obj.get_ci("deletedDate"); del && !del->is_null() && del->is_string() && !del->as_string()->empty())
        c.deleted = true;

    if (auto const* login = obj.get_ci("login"); login && login->is_object()) {
        c.encrypted_username = login->get_string_ci("username");
        c.encrypted_password = login->get_string_ci("password");
        c.encrypted_totp = login->get_string_ci("totp");
        if (auto const* uris = login->get_ci("uris"); uris && uris->is_array()) {
            for (auto const& u : *uris->as_array()) {
                if (!u.is_object())
                    continue;
                auto uri_str = u.get_string_ci("uri");
                if (uri_str.empty())
                    continue;
                auto match = static_cast<int>(u.get_int_ci("match").value_or(0));
                UriMatchType mt = UriMatchType::BaseDomain;
                if (match >= 0 && match <= 5)
                    mt = static_cast<UriMatchType>(match);
                c.uris.push_back({ std::move(uri_str), mt });
            }
        }
    }
    return c;
}

std::optional<std::string> build_encrypted_cipher_json(
    NewLogin const& login,
    BitwardenSymmetricKey const& user_key)
{
    auto enc_name = BitwardenCrypto::encrypt_string(login.name, user_key);
    auto enc_user = login.username.empty() ? std::optional<std::string>("") : BitwardenCrypto::encrypt_string(login.username, user_key);
    auto enc_pass = login.password.empty() ? std::optional<std::string>("") : BitwardenCrypto::encrypt_string(login.password, user_key);
    if (!enc_name || !enc_user || !enc_pass)
        return std::nullopt;

    std::string enc_totp;
    if (login.totp_uri.has_value() && !login.totp_uri->empty()) {
        auto r = BitwardenCrypto::encrypt_string(*login.totp_uri, user_key);
        if (!r)
            return std::nullopt;
        enc_totp = std::move(*r);
    }

    std::string enc_notes;
    if (login.notes.has_value() && !login.notes->empty()) {
        auto r = BitwardenCrypto::encrypt_string(*login.notes, user_key);
        if (!r)
            return std::nullopt;
        enc_notes = std::move(*r);
    }

    std::string uris_json = "[";
    for (size_t i = 0; i < login.uris.size(); ++i) {
        auto enc_uri = BitwardenCrypto::encrypt_string(login.uris[i].uri, user_key);
        if (!enc_uri)
            return std::nullopt;
        if (i > 0)
            uris_json += ",";
        uris_json += "{\"uri\":\"" + BitwardenProtocol::json_escape(*enc_uri) + "\",\"match\":" + std::to_string(static_cast<int>(login.uris[i].match_type)) + "}";
    }
    uris_json += "]";

    std::string json = "{";
    json += "\"type\":1,";
    json += "\"organizationId\":null,";
    json += "\"folderId\":null,";
    json += "\"name\":\"" + BitwardenProtocol::json_escape(*enc_name) + "\",";
    json += "\"notes\":" + (enc_notes.empty() ? std::string("null") : ("\"" + BitwardenProtocol::json_escape(enc_notes) + "\"")) + ",";
    json += "\"favorite\":" + std::string(login.favorite ? "true" : "false") + ",";
    json += "\"reprompt\":0,";
    json += "\"login\":{";
    json += "\"username\":" + (enc_user->empty() ? std::string("null") : ("\"" + BitwardenProtocol::json_escape(*enc_user) + "\"")) + ",";
    json += "\"password\":" + (enc_pass->empty() ? std::string("null") : ("\"" + BitwardenProtocol::json_escape(*enc_pass) + "\"")) + ",";
    json += "\"totp\":" + (enc_totp.empty() ? std::string("null") : ("\"" + BitwardenProtocol::json_escape(enc_totp) + "\"")) + ",";
    json += "\"uris\":" + uris_json;
    json += "}}";
    return json;
}

void append_json(std::string& out, BwJson const& node)
{
    if (node.is_null()) {
        out += "null";
    } else if (auto const* b = std::get_if<bool>(&node.value)) {
        out += *b ? "true" : "false";
    } else if (auto const* d = std::get_if<double>(&node.value)) {
        if (std::isfinite(*d) && std::floor(*d) == *d && std::fabs(*d) < 9.0e15) {
            out += std::to_string(static_cast<long long>(*d));
        } else {
            char buf[32];
            std::snprintf(buf, sizeof(buf), "%.17g", *d);
            out += buf;
        }
    } else if (auto const* str = node.as_string()) {
        out += "\"" + BitwardenProtocol::json_escape(*str) + "\"";
    } else if (auto const* arr = node.as_array()) {
        out += "[";
        for (size_t i = 0; i < arr->size(); ++i) {
            if (i > 0)
                out += ",";
            append_json(out, (*arr)[i]);
        }
        out += "]";
    } else if (auto const* obj = node.as_object()) {
        out += "{";
        bool first = true;
        for (auto const& [k, v] : *obj) {
            if (!first)
                out += ",";
            first = false;
            out += "\"" + BitwardenProtocol::json_escape(k) + "\":";
            append_json(out, v);
        }
        out += "}";
    }
}

std::string serialize_json(BwJson const& node)
{
    std::string out;
    append_json(out, node);
    return out;
}

std::string percent_decode(std::string_view in)
{
    auto hex = [](char c) -> int {
        if (c >= '0' && c <= '9')
            return c - '0';
        if (c >= 'a' && c <= 'f')
            return c - 'a' + 10;
        if (c >= 'A' && c <= 'F')
            return c - 'A' + 10;
        return -1;
    };
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '+') {
            out.push_back(' ');
        } else if (in[i] == '%' && i + 2 < in.size() && hex(in[i + 1]) >= 0 && hex(in[i + 2]) >= 0) {
            out.push_back(static_cast<char>(hex(in[i + 1]) * 16 + hex(in[i + 2])));
            i += 2;
        } else {
            out.push_back(in[i]);
        }
    }
    return out;
}

// Splits "scheme://host[:port]/path?query#frag" into lowercase origin, path, and query.
struct SplitUrl {
    std::string origin;
    std::string path;
    std::string query;
};

std::optional<SplitUrl> split_url(std::string_view url)
{
    auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos)
        return std::nullopt;
    auto authority_start = scheme_end + 3;
    auto path_start = url.find_first_of("/?#", authority_start);
    SplitUrl out;
    out.origin = std::string(url.substr(0, path_start == std::string_view::npos ? url.size() : path_start));
    std::transform(out.origin.begin(), out.origin.end(), out.origin.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (path_start == std::string_view::npos)
        return out;
    auto rest = url.substr(path_start);
    if (auto hash = rest.find('#'); hash != std::string_view::npos)
        rest = rest.substr(0, hash);
    auto q = rest.find('?');
    out.path = std::string(rest.substr(0, q));
    if (q != std::string_view::npos)
        out.query = std::string(rest.substr(q + 1));
    return out;
}

std::optional<std::string> query_param(std::string_view query, std::string_view name)
{
    size_t pos = 0;
    while (pos <= query.size()) {
        auto amp = query.find('&', pos);
        auto part = query.substr(pos, amp == std::string_view::npos ? std::string_view::npos : amp - pos);
        auto eq = part.find('=');
        if (eq != std::string_view::npos && part.substr(0, eq) == name)
            return percent_decode(part.substr(eq + 1));
        if (amp == std::string_view::npos)
            break;
        pos = amp + 1;
    }
    return std::nullopt;
}

std::vector<std::pair<std::string, std::string>> anonymous_api_headers(std::string_view device_identifier)
{
    return {
        { "Content-Type", "application/json; charset=utf-8" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(BitwardenProtocol::CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(BitwardenProtocol::CLIENT_VERSION) },
        { "Device-Type", BitwardenProtocol::device_type_code() },
        // The server scopes emailed codes to the device that asks for them.
        { "Device-Identifier", std::string(device_identifier) },
    };
}

} // namespace

BitwardenEndpoints BitwardenEndpoints::for_region(BitwardenRegion region, std::string_view custom_base_url)
{
    switch (region) {
    case BitwardenRegion::US:
        return { "https://identity.bitwarden.com", "https://api.bitwarden.com", "https://vault.bitwarden.com" };
    case BitwardenRegion::EU:
        return { "https://identity.bitwarden.eu", "https://api.bitwarden.eu", "https://vault.bitwarden.eu" };
    case BitwardenRegion::Custom: {
        auto base = trim_trailing_slash(custom_base_url);
        return { base + "/identity", base + "/api", base };
    }
    }
    return { "https://identity.bitwarden.com", "https://api.bitwarden.com", "https://vault.bitwarden.com" };
}

bool BitwardenTwoFactorChallenge::has_provider(BitwardenTwoFactorProvider p) const
{
    return std::find(available_providers.begin(), available_providers.end(), static_cast<int>(p)) != available_providers.end();
}

std::optional<BitwardenTwoFactorProvider> BitwardenTwoFactorChallenge::preferred_provider(bool webauthn_supported) const
{
    // Bitwarden's clients rank the methods this way: an organization's Duo, then a security key,
    // YubiKey OTP, Duo, an authenticator app, and email last.
    using P = BitwardenTwoFactorProvider;
    for (auto p : { P::OrganizationDuo, P::WebAuthn, P::YubiKey, P::Duo, P::Authenticator, P::Email }) {
        if (p == P::WebAuthn && !webauthn_supported)
            continue;
        if (has_provider(p))
            return p;
    }
    return std::nullopt;
}

std::string BitwardenProtocol::device_type_code()
{
#if defined(__APPLE__)
    return "2"; // macOS Desktop
#else
    return "8"; // Linux Desktop
#endif
}

std::string BitwardenProtocol::url_encode(std::string_view input)
{
    static constexpr char HEX[] = "0123456789ABCDEF";
    std::string out;
    out.reserve(input.size() * 3 / 2);
    for (unsigned char c : input) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')
            || c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(HEX[(c >> 4) & 0x0F]);
            out.push_back(HEX[c & 0x0F]);
        }
    }
    return out;
}

std::string BitwardenProtocol::json_escape(std::string_view input)
{
    std::string out;
    out.reserve(input.size() + 8);
    for (unsigned char c : input) {
        switch (c) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\b':
            out += "\\b";
            break;
        case '\f':
            out += "\\f";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (c < 0x20) {
                char buf[8];
                std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                out += buf;
            } else {
                out.push_back(static_cast<char>(c));
            }
            break;
        }
    }
    return out;
}

BitwardenHttpRequest BitwardenProtocol::build_prelogin_request(
    BitwardenEndpoints const& endpoints,
    std::string_view email)
{
    auto norm = BitwardenCrypto::normalize_email(email);
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.identity_url) + "/accounts/prelogin";
    req.headers = {
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };
    req.body = "{\"email\":\"" + json_escape(norm) + "\"}";
    return req;
}

std::optional<BitwardenKdfConfig> BitwardenProtocol::parse_prelogin_response(std::string_view json)
{
    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_object())
        return std::nullopt;

    auto kdf_int = root->get_int_ci("kdf");
    auto iterations = root->get_int_ci("kdfIterations");
    if (!kdf_int.has_value() || !iterations.has_value() || *iterations <= 0)
        return std::nullopt;

    BitwardenKdfConfig cfg;
    if (*kdf_int == 0) {
        cfg.type = BitwardenKdfType::Pbkdf2Sha256;
        cfg.iterations = static_cast<uint32_t>(*iterations);
        return cfg;
    }
    if (*kdf_int == 1) {
        cfg.type = BitwardenKdfType::Argon2id;
        cfg.iterations = static_cast<uint32_t>(*iterations);
        cfg.memory_mb = static_cast<uint32_t>(root->get_int_ci("kdfMemory").value_or(64));
        cfg.parallelism = static_cast<uint32_t>(root->get_int_ci("kdfParallelism").value_or(4));
        return cfg;
    }
    return std::nullopt;
}

BitwardenHttpRequest BitwardenProtocol::build_password_token_request(
    BitwardenEndpoints const& endpoints,
    std::string_view email,
    std::string_view master_password_hash,
    std::string_view device_identifier,
    std::string_view device_name,
    std::optional<int> two_factor_provider,
    std::optional<std::string_view> two_factor_token,
    std::optional<std::string_view> new_device_otp,
    bool remember_two_factor)
{
    auto norm = BitwardenCrypto::normalize_email(email);
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.identity_url) + "/connect/token";
    req.headers = {
        { "Content-Type", "application/x-www-form-urlencoded; charset=utf-8" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
        { "Auth-Email", BitwardenCrypto::auth_email_header(norm) },
    };

    std::string body;
    body += "grant_type=password";
    body += "&scope=api%20offline_access";
    body += "&client_id=" + url_encode(CLIENT_NAME);
    body += "&deviceType=" + url_encode(device_type_code());
    body += "&deviceIdentifier=" + url_encode(device_identifier);
    body += "&deviceName=" + url_encode(device_name);
    body += "&username=" + url_encode(norm);
    body += "&password=" + url_encode(master_password_hash);
    if (two_factor_provider.has_value() && two_factor_token.has_value()) {
        body += "&twoFactorProvider=" + std::to_string(*two_factor_provider);
        body += "&twoFactorToken=" + url_encode(*two_factor_token);
        // A remember token is itself the second factor, so it never asks for another one.
        bool remember = remember_two_factor && *two_factor_provider != static_cast<int>(BitwardenTwoFactorProvider::Remember);
        body += remember ? "&twoFactorRemember=1" : "&twoFactorRemember=0";
    }
    if (new_device_otp.has_value() && !new_device_otp->empty()) {
        body += "&newDeviceOtp=" + url_encode(*new_device_otp);
    }
    req.body = std::move(body);
    return req;
}

BitwardenHttpRequest BitwardenProtocol::build_send_email_login_request(
    BitwardenEndpoints const& endpoints,
    std::string_view email,
    std::string_view master_password_hash,
    std::string_view device_identifier,
    std::string_view sso_email_2fa_session_token)
{
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.api_url) + "/two-factor/send-email-login";
    req.headers = anonymous_api_headers(device_identifier);
    std::string body = "{";
    body += "\"email\":\"" + json_escape(BitwardenCrypto::normalize_email(email)) + "\",";
    body += "\"masterPasswordHash\":\"" + json_escape(master_password_hash) + "\",";
    body += "\"deviceIdentifier\":\"" + json_escape(device_identifier) + "\"";
    if (!sso_email_2fa_session_token.empty())
        body += ",\"ssoEmail2FaSessionToken\":\"" + json_escape(sso_email_2fa_session_token) + "\"";
    body += "}";
    req.body = std::move(body);
    return req;
}

BitwardenHttpRequest BitwardenProtocol::build_resend_new_device_otp_request(
    BitwardenEndpoints const& endpoints,
    std::string_view email,
    std::string_view master_password_hash,
    std::string_view device_identifier)
{
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.api_url) + "/accounts/resend-new-device-otp";
    req.headers = anonymous_api_headers(device_identifier);
    req.body = "{\"email\":\"" + json_escape(BitwardenCrypto::normalize_email(email)) + "\",\"masterPasswordHash\":\"" + json_escape(master_password_hash) + "\"}";
    return req;
}

std::optional<std::vector<uint8_t>> BitwardenProtocol::base64url_decode(std::string_view input)
{
    std::string b64(input);
    for (auto& c : b64) {
        if (c == '-')
            c = '+';
        else if (c == '_')
            c = '/';
    }
    while (b64.size() % 4 != 0)
        b64.push_back('=');
    return base64_decode(b64);
}

std::optional<BitwardenWebAuthnRequest> BitwardenProtocol::parse_webauthn_options(std::string_view options_json)
{
    auto root = MiniJson::Parser::parse(options_json);
    if (!root || !root->is_object())
        return std::nullopt;
    BitwardenWebAuthnRequest req;
    req.challenge = root->get_string_ci("challenge");
    req.rp_id = root->get_string_ci("rpId");
    if (req.challenge.empty() || req.rp_id.empty() || !base64url_decode(req.challenge))
        return std::nullopt;
    if (auto uv = root->get_string_ci("userVerification"); !uv.empty())
        req.user_verification = uv;
    if (auto const* ext = root->get_ci("extensions"); ext && ext->is_object())
        req.app_id = ext->get_string_ci("appid");
    if (auto const* allow = root->get_ci("allowCredentials"); allow && allow->is_array()) {
        for (auto const& cred : *allow->as_array()) {
            if (!cred.is_object())
                continue;
            if (auto id = base64url_decode(cred.get_string_ci("id")); id && !id->empty())
                req.allow_credential_ids.push_back(std::move(*id));
        }
    }
    // Bitwarden only asks for keys the account registered, so an empty list means there's nothing to use.
    if (req.allow_credential_ids.empty())
        return std::nullopt;
    return req;
}

std::string BitwardenProtocol::webauthn_origin(BitwardenEndpoints const& endpoints)
{
    auto parts = split_url(trim_trailing_slash(endpoints.vault_url) + "/");
    return parts ? parts->origin : std::string {};
}

std::string BitwardenProtocol::build_webauthn_client_data(std::string_view challenge_b64url, std::string_view origin)
{
    return "{\"type\":\"webauthn.get\",\"challenge\":\"" + json_escape(challenge_b64url)
        + "\",\"origin\":\"" + json_escape(origin) + "\",\"crossOrigin\":false}";
}

std::vector<uint8_t> BitwardenProtocol::sha256(std::string_view data)
{
    std::vector<uint8_t> out(SHA256_DIGEST_LENGTH);
    SHA256(reinterpret_cast<unsigned char const*>(data.data()), data.size(), out.data());
    return out;
}

std::string BitwardenProtocol::build_webauthn_token(
    std::span<uint8_t const> credential_id,
    std::span<uint8_t const> authenticator_data,
    std::string_view client_data_json,
    std::span<uint8_t const> signature,
    bool used_app_id)
{
    auto id = base64url_encode(credential_id);
    std::span<uint8_t const> client_data { reinterpret_cast<uint8_t const*>(client_data_json.data()), client_data_json.size() };
    std::string json = "{";
    json += "\"id\":\"" + id + "\",";
    json += "\"rawId\":\"" + id + "\",";
    json += "\"type\":\"public-key\",";
    json += used_app_id ? "\"extensions\":{\"appid\":true}," : "\"extensions\":{},";
    json += "\"response\":{";
    json += "\"authenticatorData\":\"" + base64url_encode(authenticator_data) + "\",";
    json += "\"clientDataJson\":\"" + base64url_encode(client_data) + "\",";
    json += "\"signature\":\"" + base64url_encode(signature) + "\"";
    json += "}}";
    return json;
}

std::optional<std::string> BitwardenProtocol::duo_token_from_redirect(std::string_view url, BitwardenEndpoints const& endpoints)
{
    auto parts = split_url(url);
    auto vault = split_url(trim_trailing_slash(endpoints.vault_url) + "/");
    if (!parts || !vault)
        return std::nullopt;
    // The connector page then hands off to bitwarden://duo-callback, which a page load may show first.
    bool is_app_callback = parts->origin == "bitwarden://duo-callback" && (parts->path.empty() || parts->path == "/");
    if (!is_app_callback) {
        if (parts->origin != vault->origin)
            return std::nullopt;
        // A self-hosted vault can live under a path, e.g. https://example.com/bitwarden.
        auto expected_path = trim_trailing_slash(vault->path) + "/duo-redirect-connector.html";
        if (parts->path != expected_path)
            return std::nullopt;
    }
    auto code = query_param(parts->query, "code");
    auto state = query_param(parts->query, "state");
    if (!code || !state || code->empty() || state->empty())
        return std::nullopt;
    return *code + "|" + *state;
}

bool BitwardenProtocol::is_valid_duo_auth_url(std::string_view url)
{
    // Same rule as Bitwarden's duo-redirect connector: https, no credentials or odd port, and a
    // host of the form api-<letters/digits>.duosecurity.com or .duofederal.com.
    auto parts = split_url(url);
    if (!parts || !parts->origin.starts_with("https://"))
        return false;
    std::string_view host = std::string_view(parts->origin).substr(8);
    if (host.find('@') != std::string_view::npos)
        return false;
    if (auto colon = host.find(':'); colon != std::string_view::npos) {
        if (host.substr(colon + 1) != "443")
            return false;
        host = host.substr(0, colon);
    }
    if (!host.starts_with("api-"))
        return false;
    auto dot = host.find('.');
    if (dot == std::string_view::npos || dot <= 4)
        return false;
    for (char c : host.substr(4, dot - 4)) {
        if (!std::isalnum(static_cast<unsigned char>(c)))
            return false;
    }
    auto domain = host.substr(dot + 1);
    return domain == "duosecurity.com" || domain == "duofederal.com";
}

BitwardenHttpRequest BitwardenProtocol::build_api_key_token_request(
    BitwardenEndpoints const& endpoints,
    std::string_view client_id,
    std::string_view client_secret,
    std::string_view device_identifier,
    std::string_view device_name)
{
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.identity_url) + "/connect/token";
    req.headers = {
        { "Content-Type", "application/x-www-form-urlencoded; charset=utf-8" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };

    std::string body;
    body += "grant_type=client_credentials";
    body += "&scope=api";
    body += "&client_id=" + url_encode(client_id);
    body += "&client_secret=" + url_encode(client_secret);
    body += "&deviceType=" + url_encode(device_type_code());
    body += "&deviceIdentifier=" + url_encode(device_identifier);
    body += "&deviceName=" + url_encode(device_name);
    req.body = std::move(body);
    return req;
}

BitwardenHttpRequest BitwardenProtocol::build_refresh_token_request(
    BitwardenEndpoints const& endpoints,
    std::string_view refresh_token)
{
    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.identity_url) + "/connect/token";
    req.headers = {
        { "Content-Type", "application/x-www-form-urlencoded; charset=utf-8" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };
    req.body = "grant_type=refresh_token&client_id=" + url_encode(CLIENT_NAME) + "&refresh_token=" + url_encode(refresh_token);
    return req;
}

BitwardenTokenResponse BitwardenProtocol::parse_token_response(int http_status, std::string_view json)
{
    BitwardenTokenResponse res;
    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_object()) {
        res.error = "Invalid JSON response from Bitwarden identity server (HTTP " + std::to_string(http_status) + ")";
        return res;
    }

    if (http_status >= 200 && http_status < 300) {
        res.access_token = root->get_string_ci("access_token");
        res.refresh_token = root->get_string_ci("refresh_token");
        res.expires_in = root->get_int_ci("expires_in").value_or(3600);
        res.protected_symmetric_key = root->get_string_ci("Key");
        res.private_key = root->get_string_ci("PrivateKey");
        res.two_factor_remember_token = root->get_string_ci("TwoFactorToken");
        if (auto kdf = root->get_int_ci("Kdf")) {
            res.kdf.type = (*kdf == 1) ? BitwardenKdfType::Argon2id : BitwardenKdfType::Pbkdf2Sha256;
            res.kdf.iterations = static_cast<uint32_t>(root->get_int_ci("KdfIterations").value_or(600000));
            res.kdf.memory_mb = static_cast<uint32_t>(root->get_int_ci("KdfMemory").value_or(64));
            res.kdf.parallelism = static_cast<uint32_t>(root->get_int_ci("KdfParallelism").value_or(4));
        }
        if (res.access_token.empty()) {
            res.error = "Token response missing access_token";
            return res;
        }
        res.ok = true;
        return res;
    }

    auto err = root->get_string_ci("error");
    auto err_desc = root->get_string_ci("error_description");
    if (auto const* err_model = root->get_ci("ErrorModel"); err_model && err_model->is_object()) {
        auto msg = err_model->get_string_ci("Message");
        if (!msg.empty())
            err_desc = msg;
    }

    if (auto const* two_fa = root->get_ci("TwoFactorProviders2"); two_fa && two_fa->is_object()) {
        BitwardenTwoFactorChallenge challenge;
        challenge.message = err_desc.empty() ? "Two-step login required" : err_desc;
        for (auto const& [provider_key, data] : *two_fa->as_object()) {
            if (provider_key.empty())
                continue;
            char* end_ptr = nullptr;
            long val = std::strtol(provider_key.c_str(), &end_ptr, 10);
            if (end_ptr != provider_key.c_str() + provider_key.size())
                continue;
            challenge.available_providers.push_back(static_cast<int>(val));
            switch (static_cast<BitwardenTwoFactorProvider>(val)) {
            case BitwardenTwoFactorProvider::Email:
                challenge.email_hint = data.get_string_ci("Email");
                break;
            case BitwardenTwoFactorProvider::Duo:
            case BitwardenTwoFactorProvider::OrganizationDuo:
                // An organization's Duo wins over the member's own, as it does in Bitwarden's apps.
                if (challenge.duo_auth_url.empty() || val == static_cast<long>(BitwardenTwoFactorProvider::OrganizationDuo))
                    challenge.duo_auth_url = data.get_string_ci("AuthUrl");
                break;
            case BitwardenTwoFactorProvider::WebAuthn:
                if (data.is_object())
                    challenge.webauthn_options_json = serialize_json(data);
                break;
            default:
                break;
            }
        }
        std::sort(challenge.available_providers.begin(), challenge.available_providers.end());
        challenge.sso_email_2fa_session_token = root->get_string_ci("SsoEmail2faSessionToken");
        res.challenge = std::move(challenge);
        res.error = "Two-step login required";
        return res;
    }

    auto err_desc_lower = err_desc;
    std::transform(err_desc_lower.begin(), err_desc_lower.end(), err_desc_lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    if (err_desc_lower.find("new device verification") != std::string::npos || err == "device_error") {
        BitwardenTwoFactorChallenge challenge;
        challenge.is_new_device_verification = true;
        // The server has already emailed the code by the time it says this.
        challenge.message = "Bitwarden doesn't know this device yet. Enter the verification code it just emailed you.";
        res.error = challenge.message;
        res.challenge = std::move(challenge);
        return res;
    }

    // `invalid_grant` on a refresh or API-key request means the credential itself is no good
    // (expired, revoked, or the password changed), so retrying it will never work.
    res.credentials_rejected = err == "invalid_grant" || err == "invalid_client";
    res.error = !err_desc.empty() ? err_desc : (!err.empty() ? err : ("Authentication failed (HTTP " + std::to_string(http_status) + ")"));
    return res;
}

BitwardenHttpRequest BitwardenProtocol::build_sync_request(
    BitwardenEndpoints const& endpoints,
    std::string_view access_token)
{
    BitwardenHttpRequest req;
    req.method = "GET";
    req.url = trim_trailing_slash(endpoints.api_url) + "/sync?excludeDomains=true";
    req.headers = {
        { "Authorization", "Bearer " + std::string(access_token) },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };
    return req;
}

BitwardenSyncResult BitwardenProtocol::parse_sync_response(int http_status, std::string_view json)
{
    BitwardenSyncResult res;
    if (http_status < 200 || http_status >= 300) {
        res.error = "Sync failed (HTTP " + std::to_string(http_status) + ")";
        return res;
    }

    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_object()) {
        res.error = "Invalid JSON in Bitwarden sync response";
        return res;
    }

    if (auto const* profile = root->get_ci("profile"); profile && profile->is_object()) {
        res.profile_email = profile->get_string_ci("email");
        res.protected_symmetric_key = profile->get_string_ci("key");
        res.encrypted_private_key = profile->get_string_ci("privateKey");
        if (auto const* orgs = profile->get_ci("organizations"); orgs && orgs->is_array()) {
            for (auto const& org : *orgs->as_array()) {
                if (!org.is_object())
                    continue;
                auto oid = org.get_string_ci("id");
                auto okey = org.get_string_ci("key");
                if (!oid.empty() && !okey.empty())
                    res.encrypted_org_keys.emplace(std::move(oid), std::move(okey));
            }
        }
    }

    if (auto const* ciphers = root->get_ci("ciphers"); ciphers && ciphers->is_array()) {
        for (auto const& cnode : *ciphers->as_array()) {
            if (!cnode.is_object())
                continue;
            auto cipher = parse_cipher_node(cnode);
            if (!cipher.id.empty() && !cipher.deleted && cipher.type == 1)
                res.ciphers.push_back(std::move(cipher));
        }
    }

    res.ok = true;
    return res;
}

std::map<std::string, BitwardenSymmetricKey> BitwardenProtocol::unwrap_organization_keys(
    std::string_view encrypted_private_key,
    std::map<std::string, std::string> const& encrypted_org_keys,
    BitwardenSymmetricKey const& user_key)
{
    std::map<std::string, BitwardenSymmetricKey> out;
    if (encrypted_private_key.empty() || encrypted_org_keys.empty() || !user_key.is_valid())
        return out;

    auto pkcs8_der = BitwardenCrypto::decrypt_bytes(encrypted_private_key, user_key);
    if (!pkcs8_der)
        return out;

    for (auto const& [org_id, enc_key] : encrypted_org_keys) {
        auto unwrapped = BitwardenCrypto::rsa_decrypt(enc_key, pkcs8_der->span());
        if (!unwrapped)
            continue;
        auto sym = BitwardenSymmetricKey::from_bytes(unwrapped->span());
        if (sym)
            out.emplace(org_id, std::move(*sym));
    }
    return out;
}

std::optional<BitwardenDecryptedLogin> BitwardenProtocol::decrypt_cipher(
    BitwardenRawCipher const& cipher,
    BitwardenSymmetricKey const& user_key,
    std::map<std::string, BitwardenSymmetricKey> const& org_keys,
    std::string_view account_id)
{
    if (cipher.type != 1 || cipher.deleted)
        return std::nullopt;

    BitwardenSymmetricKey const* base_key = &user_key;
    if (!cipher.organization_id.empty()) {
        auto it = org_keys.find(cipher.organization_id);
        if (it == org_keys.end())
            return std::nullopt;
        base_key = &it->second;
    }

    BitwardenSymmetricKey per_cipher_key;
    BitwardenSymmetricKey const* active_key = base_key;
    if (!cipher.encrypted_key.empty()) {
        auto raw_ck = BitwardenCrypto::decrypt_bytes(cipher.encrypted_key, *base_key);
        if (!raw_ck)
            return std::nullopt;
        auto ck = BitwardenSymmetricKey::from_bytes(raw_ck->span());
        if (!ck)
            return std::nullopt;
        per_cipher_key = std::move(*ck);
        active_key = &per_cipher_key;
    }

    auto dec_opt = [&](std::string const& enc) -> std::string {
        if (enc.empty())
            return {};
        auto res = BitwardenCrypto::decrypt_string(enc, *active_key);
        return res.value_or(std::string {});
    };

    BitwardenDecryptedLogin out;
    out.organization_id = cipher.organization_id;
    out.summary.provider = ProviderKind::Bitwarden;
    out.summary.provider_account_id = std::string(account_id);
    out.summary.id = cipher.id;
    out.summary.name = dec_opt(cipher.encrypted_name);
    out.summary.username = dec_opt(cipher.encrypted_username);
    out.summary.favorite = cipher.favorite;

    out.secret.username = out.summary.username;
    out.secret.password = dec_opt(cipher.encrypted_password);
    out.summary.has_password = !out.secret.password.empty();

    if (!cipher.encrypted_totp.empty()) {
        auto totp = dec_opt(cipher.encrypted_totp);
        if (!totp.empty()) {
            out.summary.has_totp = true;
            out.secret.totp_uri = std::move(totp);
        }
    }
    if (!cipher.encrypted_notes.empty()) {
        auto notes = dec_opt(cipher.encrypted_notes);
        if (!notes.empty())
            out.secret.notes = std::move(notes);
    }

    for (auto const& u : cipher.uris) {
        auto dec_uri = dec_opt(u.encrypted_uri);
        if (!dec_uri.empty())
            out.summary.uris.push_back({ std::move(dec_uri), u.match_type });
    }

    return out;
}

std::optional<BitwardenHttpRequest> BitwardenProtocol::build_create_cipher_request(
    BitwardenEndpoints const& endpoints,
    std::string_view access_token,
    NewLogin const& login,
    BitwardenSymmetricKey const& user_key)
{
    auto body = build_encrypted_cipher_json(login, user_key);
    if (!body)
        return std::nullopt;

    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_trailing_slash(endpoints.api_url) + "/ciphers";
    req.headers = {
        { "Authorization", "Bearer " + std::string(access_token) },
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };
    req.body = std::move(*body);
    return req;
}

std::optional<BitwardenHttpRequest> BitwardenProtocol::build_update_cipher_request(
    BitwardenEndpoints const& endpoints,
    std::string_view access_token,
    std::string_view cipher_id,
    NewLogin const& full_login,
    BitwardenSymmetricKey const& user_key)
{
    if (cipher_id.empty())
        return std::nullopt;
    auto body = build_encrypted_cipher_json(full_login, user_key);
    if (!body)
        return std::nullopt;

    BitwardenHttpRequest req;
    req.method = "PUT";
    req.url = trim_trailing_slash(endpoints.api_url) + "/ciphers/" + url_encode(cipher_id);
    req.headers = {
        { "Authorization", "Bearer " + std::string(access_token) },
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(CLIENT_VERSION) },
        { "Device-Type", device_type_code() },
    };
    req.body = std::move(*body);
    return req;
}

std::optional<BitwardenRawCipher> BitwardenProtocol::parse_single_cipher_response(int http_status, std::string_view json)
{
    if (http_status < 200 || http_status >= 300)
        return std::nullopt;
    auto root = MiniJson::Parser::parse(json);
    if (!root || !root->is_object())
        return std::nullopt;
    auto cipher = parse_cipher_node(*root);
    if (cipher.id.empty())
        return std::nullopt;
    return cipher;
}


void BitwardenPasskey::cleanse()
{
    if (!private_key.empty())
        cleanse_memory(private_key.data(), private_key.size());
    private_key.clear();
}

namespace {

std::optional<BitwardenSymmetricKey> resolve_cipher_key(
    BitwardenRawCipher const& cipher,
    BitwardenSymmetricKey const& user_key,
    std::map<std::string, BitwardenSymmetricKey> const& org_keys)
{
    BitwardenSymmetricKey const* base_key = &user_key;
    if (!cipher.organization_id.empty()) {
        auto it = org_keys.find(cipher.organization_id);
        if (it == org_keys.end())
            return std::nullopt;
        base_key = &it->second;
    }
    if (!base_key->is_valid())
        return std::nullopt;
    if (cipher.encrypted_key.empty())
        return *base_key;
    auto raw = BitwardenCrypto::decrypt_bytes(cipher.encrypted_key, *base_key);
    if (!raw)
        return std::nullopt;
    return BitwardenSymmetricKey::from_bytes(raw->span());
}

// The member of an object, or a new null member when there is none. Bitwarden's casing of keys varies, so an existing
// member of another casing is the one that changes.
BwJson& member(BwJson::Object& object, std::string const& key)
{
    if (auto it = object.find(key); it != object.end())
        return it->second;
    for (auto& [k, v] : object) {
        if (MiniJson::equals_ignoring_ascii_case(k, key))
            return v;
    }
    return object[key];
}

BwJson string_or_null(std::optional<std::string> value)
{
    if (!value.has_value())
        return BwJson { nullptr };
    return BwJson { std::move(*value) };
}

std::string iso8601_now()
{
    auto now = std::time(nullptr);
    std::tm utc {};
#if defined(_WIN32)
    gmtime_s(&utc, &now);
#else
    gmtime_r(&now, &utc);
#endif
    char buffer[32];
    std::strftime(buffer, sizeof(buffer), "%Y-%m-%dT%H:%M:%S.000Z", &utc);
    return buffer;
}

std::string hex_lower(std::span<uint8_t const> bytes)
{
    static constexpr char digits[] = "0123456789abcdef";
    std::string out;
    out.reserve(bytes.size() * 2);
    for (auto byte : bytes) {
        out.push_back(digits[byte >> 4]);
        out.push_back(digits[byte & 0xf]);
    }
    return out;
}

std::optional<std::string> encrypt_optional(std::string_view value, BitwardenSymmetricKey const& key)
{
    if (value.empty())
        return std::string {};
    return BitwardenCrypto::encrypt_string(value, key);
}

// `{"uri":..., "uriChecksum":..., "match":...}`. The checksum is base64(SHA-256(uri)), encrypted like the URI.
std::optional<BwJson> encrypted_uri_node(UriRule const& rule, BitwardenSymmetricKey const& key)
{
    auto uri = BitwardenCrypto::encrypt_string(rule.uri, key);
    auto digest = BitwardenProtocol::sha256(rule.uri);
    auto checksum = BitwardenCrypto::encrypt_string(base64_encode(digest), key);
    if (!uri || !checksum)
        return std::nullopt;
    BwJson::Object object;
    object["uri"] = BwJson { std::move(*uri) };
    object["uriChecksum"] = BwJson { std::move(*checksum) };
    object["match"] = BwJson { static_cast<double>(static_cast<int>(rule.match_type)) };
    return BwJson { std::move(object) };
}

std::optional<BwJson> encrypted_passkey_node(BitwardenPasskey const& passkey, BitwardenSymmetricKey const& key)
{
    auto enc = [&](std::string_view value) { return BitwardenCrypto::encrypt_string(value, key); };
    auto credential_id = enc(BitwardenProtocol::passkey_credential_id_to_string(passkey.credential_id));
    auto key_type = enc("public-key");
    auto key_algorithm = enc("ECDSA");
    auto key_curve = enc("P-256");
    auto key_value = enc(base64url_encode(passkey.private_key));
    auto rp_id = enc(passkey.rp_id);
    auto counter = enc(std::to_string(passkey.counter));
    auto discoverable = enc(passkey.discoverable ? "true" : "false");
    if (!credential_id || !key_type || !key_algorithm || !key_curve || !key_value || !rp_id || !counter || !discoverable)
        return std::nullopt;

    BwJson::Object object;
    object["credentialId"] = BwJson { std::move(*credential_id) };
    object["keyType"] = BwJson { std::move(*key_type) };
    object["keyAlgorithm"] = BwJson { std::move(*key_algorithm) };
    object["keyCurve"] = BwJson { std::move(*key_curve) };
    object["keyValue"] = BwJson { std::move(*key_value) };
    object["rpId"] = BwJson { std::move(*rp_id) };
    object["counter"] = BwJson { std::move(*counter) };
    object["discoverable"] = BwJson { std::move(*discoverable) };
    object["userHandle"] = BwJson { nullptr };
    object["userName"] = BwJson { nullptr };
    object["userDisplayName"] = BwJson { nullptr };
    object["rpName"] = BwJson { nullptr };
    if (passkey.user_handle.has_value()) {
        auto value = enc(base64url_encode(*passkey.user_handle));
        if (!value)
            return std::nullopt;
        object["userHandle"] = BwJson { std::move(*value) };
    }
    auto set_text = [&](char const* name, std::string const& value) {
        if (value.empty())
            return true;
        auto encrypted = enc(value);
        if (!encrypted)
            return false;
        object[name] = BwJson { std::move(*encrypted) };
        return true;
    };
    if (!set_text("userName", passkey.user_name) || !set_text("userDisplayName", passkey.user_display_name) || !set_text("rpName", passkey.rp_name))
        return std::nullopt;
    object["creationDate"] = BwJson { passkey.creation_date.empty() ? iso8601_now() : passkey.creation_date };
    return BwJson { std::move(object) };
}

std::optional<std::vector<uint8_t>> decrypted_credential_id(BwJson const& node, BitwardenSymmetricKey const& key)
{
    auto encrypted = node.get_string_ci("credentialId");
    if (encrypted.empty())
        return std::nullopt;
    auto text = BitwardenCrypto::decrypt_string(encrypted, key);
    if (!text)
        return std::nullopt;
    return BitwardenProtocol::passkey_credential_id_from_string(*text);
}

std::vector<std::pair<std::string, std::string>> cipher_api_headers(std::string_view access_token)
{
    return {
        { "Authorization", "Bearer " + std::string(access_token) },
        { "Content-Type", "application/json" },
        { "Accept", "application/json" },
        { "Bitwarden-Client-Name", std::string(BitwardenProtocol::CLIENT_NAME) },
        { "Bitwarden-Client-Version", std::string(BitwardenProtocol::CLIENT_VERSION) },
        { "Device-Type", BitwardenProtocol::device_type_code() },
    };
}

std::string trim_slash(std::string_view url)
{
    while (!url.empty() && url.back() == '/')
        url.remove_suffix(1);
    return std::string(url);
}

}

size_t BitwardenProtocol::stored_passkey_count(BitwardenRawCipher const& cipher)
{
    if (cipher.raw_json.empty())
        return 0;
    auto root = MiniJson::Parser::parse(cipher.raw_json);
    if (!root)
        return 0;
    auto const* login = root->get_ci("login");
    auto const* credentials = login ? login->get_ci("fido2Credentials") : nullptr;
    if (!credentials || !credentials->is_array())
        return 0;
    return credentials->as_array()->size();
}

std::string BitwardenProtocol::passkey_credential_id_to_string(std::span<uint8_t const> credential_id)
{
    if (credential_id.size() != 16)
        return "b64." + base64url_encode(credential_id);
    auto hex = hex_lower(credential_id);
    return hex.substr(0, 8) + "-" + hex.substr(8, 4) + "-" + hex.substr(12, 4) + "-" + hex.substr(16, 4) + "-" + hex.substr(20);
}

std::optional<std::vector<uint8_t>> BitwardenProtocol::passkey_credential_id_from_string(std::string_view text)
{
    if (text.starts_with("b64."))
        return base64url_decode(text.substr(4));
    std::vector<uint8_t> out;
    int high = -1;
    for (char c : text) {
        if (c == '-')
            continue;
        int value;
        if (c >= '0' && c <= '9')
            value = c - '0';
        else if (c >= 'a' && c <= 'f')
            value = c - 'a' + 10;
        else if (c >= 'A' && c <= 'F')
            value = c - 'A' + 10;
        else
            return std::nullopt;
        if (high < 0) {
            high = value;
        } else {
            out.push_back(static_cast<uint8_t>(high * 16 + value));
            high = -1;
        }
    }
    if (high >= 0 || out.size() != 16)
        return std::nullopt;
    return out;
}

std::vector<BitwardenPasskey> BitwardenProtocol::decrypt_passkeys(
    BitwardenRawCipher const& cipher,
    BitwardenSymmetricKey const& user_key,
    std::map<std::string, BitwardenSymmetricKey> const& org_keys)
{
    std::vector<BitwardenPasskey> out;
    if (cipher.type != 1 || cipher.deleted || cipher.raw_json.empty())
        return out;
    auto root = MiniJson::Parser::parse(cipher.raw_json);
    if (!root)
        return out;
    auto const* login = root->get_ci("login");
    auto const* credentials = login ? login->get_ci("fido2Credentials") : nullptr;
    if (!credentials || !credentials->is_array() || credentials->as_array()->empty())
        return out;
    auto key = resolve_cipher_key(cipher, user_key, org_keys);
    if (!key)
        return out;

    auto dec = [&](BwJson const& node, std::string_view name) -> std::optional<std::string> {
        auto encrypted = node.get_string_ci(name);
        if (encrypted.empty())
            return std::string {};
        return BitwardenCrypto::decrypt_string(encrypted, *key);
    };

    for (auto const& node : *credentials->as_array()) {
        if (!node.is_object())
            continue;
        auto key_type = dec(node, "keyType");
        auto algorithm = dec(node, "keyAlgorithm");
        auto curve = dec(node, "keyCurve");
        if (!key_type || *key_type != "public-key" || !algorithm || *algorithm != "ECDSA" || !curve || *curve != "P-256")
            continue;
        auto credential_id = decrypted_credential_id(node, *key);
        auto key_value = dec(node, "keyValue");
        auto rp_id = dec(node, "rpId");
        if (!credential_id || !key_value || key_value->empty() || !rp_id || rp_id->empty())
            continue;
        auto private_key = base64url_decode(*key_value);
        cleanse_string(*key_value);
        if (!private_key || private_key->empty())
            continue;

        BitwardenPasskey passkey;
        passkey.cipher_id = cipher.id;
        passkey.credential_id = std::move(*credential_id);
        passkey.private_key = std::move(*private_key);
        passkey.rp_id = std::move(*rp_id);
        passkey.rp_name = dec(node, "rpName").value_or("");
        if (auto handle = dec(node, "userHandle"); handle && !handle->empty())
            passkey.user_handle = base64url_decode(*handle);
        passkey.user_name = dec(node, "userName").value_or("");
        passkey.user_display_name = dec(node, "userDisplayName").value_or("");
        if (auto counter = dec(node, "counter"); counter && !counter->empty()) {
            char* end = nullptr;
            auto value = std::strtoul(counter->c_str(), &end, 10);
            if (end == counter->c_str() + counter->size())
                passkey.counter = static_cast<uint32_t>(value);
        }
        if (auto discoverable = dec(node, "discoverable"); discoverable && !discoverable->empty())
            passkey.discoverable = *discoverable == "true";
        passkey.creation_date = node.get_string_ci("creationDate");
        out.push_back(std::move(passkey));
    }
    return out;
}

std::optional<BitwardenHttpRequest> BitwardenProtocol::build_edit_cipher_request(
    BitwardenEndpoints const& endpoints,
    std::string_view access_token,
    BitwardenRawCipher const& existing,
    BitwardenCipherEdit const& edit,
    BitwardenSymmetricKey const& user_key,
    std::map<std::string, BitwardenSymmetricKey> const& org_keys)
{
    if (existing.id.empty() || existing.raw_json.empty())
        return std::nullopt;
    auto parsed = MiniJson::Parser::parse(existing.raw_json);
    if (!parsed || !parsed->is_object())
        return std::nullopt;
    BwJson root = std::move(*parsed);
    auto key = resolve_cipher_key(existing, user_key, org_keys);
    if (!key)
        return std::nullopt;
    auto& object = *root.as_object();

    // NB: The server's copy carries the whole cipher again as `data`. The server takes a request's `data` over its
    //     other fields, so sending it back would quietly undo every change below.
    std::erase_if(object, [](auto const& entry) { return MiniJson::equals_ignoring_ascii_case(entry.first, "data"); });

    // Only an object that we can change in place keeps what we do not model.
    auto& login_node = member(object, "login");
    if (!login_node.is_object())
        login_node = BwJson { BwJson::Object {} };
    auto& login = *login_node.as_object();

    if (edit.login.has_value()) {
        auto const& wanted = *edit.login;
        // Nothing when the old password is there but does not decrypt.
        std::optional<std::string> old_password = std::string {};
        if (auto const* encrypted = member(login, "password").as_string(); encrypted && !encrypted->empty())
            old_password = BitwardenCrypto::decrypt_string(*encrypted, *key);

        auto name = BitwardenCrypto::encrypt_string(wanted.name, *key);
        auto username = encrypt_optional(wanted.username, *key);
        auto password = encrypt_optional(wanted.password, *key);
        auto totp = encrypt_optional(wanted.totp_uri.value_or(""), *key);
        auto notes = encrypt_optional(wanted.notes.value_or(""), *key);
        if (!name || !username || !password || !totp || !notes)
            return std::nullopt;

        member(object, "name") = BwJson { std::move(*name) };
        member(object, "notes") = string_or_null(notes->empty() ? std::nullopt : std::move(notes));
        member(object, "favorite") = BwJson { wanted.favorite };
        member(login, "username") = string_or_null(username->empty() ? std::nullopt : std::move(username));
        member(login, "totp") = string_or_null(totp->empty() ? std::nullopt : std::move(totp));

        bool password_changed = !old_password.has_value() || *old_password != wanted.password;
        if (password_changed) {
            member(login, "password") = string_or_null(password->empty() ? std::nullopt : std::move(password));
            member(login, "passwordRevisionDate") = BwJson { iso8601_now() };
            if (old_password.has_value() && !old_password->empty()) {
                auto history_entry = BitwardenCrypto::encrypt_string(*old_password, *key);
                if (!history_entry)
                    return std::nullopt;
                BwJson::Object entry;
                entry["password"] = BwJson { std::move(*history_entry) };
                entry["lastUsedDate"] = BwJson { iso8601_now() };
                auto& history = member(object, "passwordHistory");
                BwJson::Array entries;
                entries.push_back(BwJson { std::move(entry) });
                if (auto const* previous = history.as_array()) {
                    for (auto const& item : *previous) {
                        if (entries.size() >= 5)
                            break;
                        entries.push_back(item);
                    }
                }
                history = BwJson { std::move(entries) };
            }
            if (old_password.has_value())
                cleanse_string(*old_password);
        }

        // A URI that is already there keeps its node (and checksum); a new one gets a fresh node.
        BwJson::Array old_uris;
        if (auto const* array = member(login, "uris").as_array())
            old_uris = *array;
        BwJson::Array uris;
        for (auto const& rule : wanted.uris) {
            std::optional<BwJson> reused;
            for (auto const& node : old_uris) {
                auto encrypted = node.get_string_ci("uri");
                if (encrypted.empty())
                    continue;
                auto value = BitwardenCrypto::decrypt_string(encrypted, *key);
                auto match = node.get_int_ci("match");
                bool same_match = match.has_value() ? *match == static_cast<int>(rule.match_type) : rule.match_type == UriMatchType::BaseDomain;
                if (value && *value == rule.uri && same_match) {
                    reused = node;
                    break;
                }
            }
            if (!reused)
                reused = encrypted_uri_node(rule, *key);
            if (!reused)
                return std::nullopt;
            uris.push_back(std::move(*reused));
        }
        member(login, "uris") = BwJson { std::move(uris) };
    }

    if (edit.set_passkey.has_value() || edit.remove_passkey_id.has_value()) {
        auto& credentials_node = member(login, "fido2Credentials");
        BwJson::Array credentials;
        if (auto const* array = credentials_node.as_array())
            credentials = *array;
        if (edit.remove_passkey_id.has_value()) {
            std::erase_if(credentials, [&](BwJson const& node) {
                auto id = decrypted_credential_id(node, *key);
                return id && *id == *edit.remove_passkey_id;
            });
        }
        if (edit.set_passkey.has_value()) {
            // NB: Never replace a passkey, not even one that Superbird cannot read (another key type, or one that
            //     does not decrypt): other Bitwarden clients may still sign in with it.
            if (!credentials.empty())
                return std::nullopt;
            auto node = encrypted_passkey_node(*edit.set_passkey, *key);
            if (!node)
                return std::nullopt;
            credentials.push_back(std::move(*node));
        }
        // NB: Bitwarden's own clients send null for a login without passkeys, and the server may keep the old list
        //     when it gets an empty one.
        if (credentials.empty())
            credentials_node = BwJson {};
        else
            credentials_node = BwJson { std::move(credentials) };
    }

    // The server turns down the update when someone changed the cipher since we read it.
    if (auto revision = root.get_string_ci("revisionDate"); !revision.empty())
        member(object, "lastKnownRevisionDate") = BwJson { revision };

    BitwardenHttpRequest req;
    req.method = "PUT";
    req.url = trim_slash(endpoints.api_url) + "/ciphers/" + url_encode(existing.id);
    req.headers = cipher_api_headers(access_token);
    req.body = serialize_json(root);
    return req;
}

std::optional<BitwardenHttpRequest> BitwardenProtocol::build_create_passkey_cipher_request(
    BitwardenEndpoints const& endpoints,
    std::string_view access_token,
    BitwardenPasskey const& passkey,
    BitwardenSymmetricKey const& user_key)
{
    if (!user_key.is_valid() || passkey.rp_id.empty() || passkey.private_key.empty())
        return std::nullopt;
    NewLogin login;
    login.name = passkey.rp_name.empty() ? passkey.rp_id : passkey.rp_name;
    login.username = passkey.user_name;
    login.uris.push_back({ "https://" + passkey.rp_id, UriMatchType::BaseDomain });
    auto body = build_encrypted_cipher_json(login, user_key);
    if (!body)
        return std::nullopt;
    auto parsed = MiniJson::Parser::parse(*body);
    if (!parsed || !parsed->is_object())
        return std::nullopt;
    BwJson root = std::move(*parsed);
    auto& object = *root.as_object();
    auto& login_node = member(object, "login");
    if (!login_node.is_object())
        return std::nullopt;
    auto node = encrypted_passkey_node(passkey, user_key);
    if (!node)
        return std::nullopt;
    BwJson::Array credentials;
    credentials.push_back(std::move(*node));
    member(*login_node.as_object(), "fido2Credentials") = BwJson { std::move(credentials) };

    BitwardenHttpRequest req;
    req.method = "POST";
    req.url = trim_slash(endpoints.api_url) + "/ciphers";
    req.headers = cipher_api_headers(access_token);
    req.body = serialize_json(root);
    return req;
}

}
