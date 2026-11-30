/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Format.h>
#include <AK/Memory.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordsActions.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasskeyBridge.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasswordManagerService.h>
#include <UI/Qt/Superbird/Modules/Passwords/Providers/BitwardenProvider.h>

#include <QApplication>
#include <QCryptographicHash>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>

namespace Superbird::Passwords {

static constexpr StringView OPT_BITWARDEN_PASSKEYS = "bitwarden_passkeys"sv;
static constexpr StringView OPT_BITWARDEN_PASSKEYS_SAVE = "bitwarden_passkeys_save"sv;

static QString to_base64url(std::span<uint8_t const> bytes)
{
    return QString::fromLatin1(QByteArray(reinterpret_cast<char const*>(bytes.data()), static_cast<qsizetype>(bytes.size()))
            .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

static std::optional<std::vector<uint8_t>> from_base64url(QString const& text)
{
    auto result = QByteArray::fromBase64Encoding(text.toLatin1(), QByteArray::Base64UrlEncoding | QByteArray::AbortOnBase64DecodingErrors);
    if (!result)
        return std::nullopt;
    return std::vector<uint8_t>(result.decoded.begin(), result.decoded.end());
}

static QString removal_failure_text(BitwardenProvider::PasskeyWriteFailure failure)
{
    using Failure = BitwardenProvider::PasskeyWriteFailure;
    switch (failure) {
    case Failure::VaultLocked:
        return QStringLiteral("Bitwarden locked before the passkey could be removed, so it is still in your vault. Unlock Bitwarden and try again.");
    case Failure::SessionEnded:
        return QStringLiteral("Your Bitwarden session ended, so the passkey is still in your vault. Unlock Bitwarden with your master password and try again.");
    case Failure::Unreachable:
        return QStringLiteral("Bitwarden couldn't be reached, so the passkey is still in your vault. Try again once you're back online.");
    case Failure::Refused:
        return QStringLiteral("Bitwarden refused the change, so the passkey is still in your vault. You can remove it in the Bitwarden app instead.");
    case Failure::NotApplied:
        return QStringLiteral("Bitwarden answered but kept the passkey, so it is still in your vault. You can remove it in the Bitwarden app instead.");
    case Failure::None:
    case Failure::Other:
        break;
    }
    return QStringLiteral("Superbird couldn't prepare the change for Bitwarden, so the passkey is still in your vault.");
}

static void cleanse(QByteArray& bytes)
{
    cleanse_memory(bytes.data(), static_cast<size_t>(bytes.size()));
}

PasskeyBridge::PasskeyBridge(PasswordManagerService& service)
    : QObject(&service)
    , m_service(service)
{
    connect(&service, &PasswordManagerService::stateChanged, this, [this] { push(); });
    Ladybird::HubConnection::on_superbird_write_external_passkey = [this](u64 request_id, ByteBuffer request) {
        handle_write(request_id, move(request));
    };
    push();
}

bool PasskeyBridge::passkeys_are_on() const
{
    return ModuleRegistry::the().is_enabled(PASSWORDS_MODULE_ID)
        && m_service.is_provider_enabled(ProviderKind::Bitwarden)
        && WindowHost::module_option_is_on(PASSWORDS_MODULE_ID, OPT_BITWARDEN_PASSKEYS);
}

bool PasskeyBridge::saving_is_on() const
{
    return passkeys_are_on() && WindowHost::module_option_is_on(PASSWORDS_MODULE_ID, OPT_BITWARDEN_PASSKEYS_SAVE);
}

void PasskeyBridge::push()
{
    auto* hub = Ladybird::HubConnection::the_if_connected();
    if (!hub)
        return;

    auto& bitwarden = m_service.bitwarden();
    bool is_open = passkeys_are_on() && bitwarden.status() == ProviderState::Unlocked;

    QJsonArray list;
    std::vector<BitwardenPasskey> passkeys;
    if (is_open)
        passkeys = bitwarden.passkeys();
    for (auto& passkey : passkeys) {
        QJsonObject item;
        item["id"] = to_base64url(passkey.credential_id);
        item["rpId"] = QString::fromStdString(passkey.rp_id);
        item["privateKey"] = to_base64url(passkey.private_key);
        if (passkey.user_handle.has_value())
            item["userHandle"] = to_base64url(*passkey.user_handle);
        item["isResidentCredential"] = passkey.discoverable;
        item["signCount"] = static_cast<qint64>(passkey.counter);
        if (!passkey.user_name.empty())
            item["userName"] = QString::fromStdString(passkey.user_name);
        if (!passkey.user_display_name.empty())
            item["userDisplayName"] = QString::fromStdString(passkey.user_display_name);
        if (auto created = QDateTime::fromString(QString::fromStdString(passkey.creation_date), Qt::ISODateWithMs); created.isValid())
            item["creationTime"] = created.toMSecsSinceEpoch();
        list.append(item);
        passkey.cleanse();
    }

    QJsonObject message;
    message["open"] = is_open;
    message["saveNew"] = is_open && saving_is_on();
    message["name"] = QStringLiteral("Bitwarden");
    message["passkeys"] = list;
    auto json = QJsonDocument(message).toJson(QJsonDocument::Compact);

    // NB: The service reports every change of any vault. The Hub reloads its passkeys on each push, so only a push
    //     that changes something goes out.
    auto digest = QCryptographicHash::hash(json, QCryptographicHash::Sha256);
    if (digest == m_last_pushed_digest) {
        cleanse(json);
        return;
    }
    m_last_pushed_digest = digest;
    hub->async_superbird_set_external_passkeys(ReadonlyBytes { reinterpret_cast<u8 const*>(json.constData()), static_cast<size_t>(json.size()) });
    cleanse(json);
}

void PasskeyBridge::handle_write(u64 request_id, ByteBuffer request)
{
    auto answer = [request_id](bool ok) {
        if (auto* hub = Ladybird::HubConnection::the_if_connected())
            hub->async_superbird_did_write_external_passkey(request_id, ok);
    };

    auto document = QJsonDocument::fromJson(QByteArray(reinterpret_cast<char const*>(request.data()), static_cast<qsizetype>(request.size())));
    secure_zero(request.data(), request.size());
    if (!document.isObject() || !passkeys_are_on() || m_service.bitwarden().status() != ProviderState::Unlocked) {
        answer(false);
        return;
    }
    auto object = document.object();
    auto credential_id = from_base64url(object["id"].toString());
    if (!credential_id.has_value() || credential_id->empty()) {
        answer(false);
        return;
    }
    auto finish = [answer](bool ok, std::string const& error) {
        if (!ok)
            warnln("Superbird: Bitwarden did not take a passkey change: {}", StringView { error.data(), error.size() });
        answer(ok);
    };

    auto op = object["op"].toString();
    if (op == QLatin1String("remove")) {
        m_service.bitwarden().remove_passkey(*credential_id, [finish = std::move(finish)](bool ok, BitwardenProvider::PasskeyWriteFailure failure, std::string error) {
            // NB: The Hub offers the passkey again. Say so, and why, since the user just asked for it to go.
            if (!ok) {
                auto* message = new QMessageBox(QMessageBox::Warning, QStringLiteral("Passkey not removed"),
                    removal_failure_text(failure), QMessageBox::Ok, QApplication::activeWindow());
                message->setAttribute(Qt::WA_DeleteOnClose);
                message->open();
            }
            finish(ok, error);
        });
        return;
    }
    if (op != QLatin1String("store") || !saving_is_on()) {
        answer(false);
        return;
    }

    auto credential = object["credential"].toObject();
    auto private_key = from_base64url(credential["privateKey"].toString());
    auto rp_id = credential["rpId"].toString().toStdString();
    if (!private_key.has_value() || private_key->empty() || rp_id.empty()) {
        answer(false);
        return;
    }
    BitwardenPasskey passkey;
    passkey.credential_id = std::move(*credential_id);
    passkey.private_key = std::move(*private_key);
    passkey.rp_id = std::move(rp_id);
    if (credential.contains(QLatin1String("userHandle")))
        passkey.user_handle = from_base64url(credential["userHandle"].toString());
    passkey.user_name = credential["userName"].toString().toStdString();
    passkey.user_display_name = credential["userDisplayName"].toString().toStdString();
    passkey.discoverable = credential["isResidentCredential"].toBool(true);
    if (credential.contains(QLatin1String("creationTime")))
        passkey.creation_date = QDateTime::fromMSecsSinceEpoch(credential["creationTime"].toInteger()).toUTC().toString(Qt::ISODateWithMs).toStdString();
    m_service.bitwarden().save_passkey(passkey, [finish = std::move(finish)](bool ok, BitwardenProvider::PasskeyWriteFailure, std::string error) {
        // NB: The passkey still works, from the keychain of this Mac. Say so, since it will not sync like the others.
        if (!ok) {
            auto* message = new QMessageBox(QMessageBox::Information, QStringLiteral("Passkey saved on this Mac only"),
                QStringLiteral("Bitwarden couldn't take the new passkey, so it is saved on this Mac only and won't sync to your other devices."),
                QMessageBox::Ok, QApplication::activeWindow());
            message->setAttribute(Qt::WA_DeleteOnClose);
            message->open();
        }
        finish(ok, error);
    });
    passkey.cleanse();
}

}
