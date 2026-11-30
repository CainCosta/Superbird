/*
 * Copyright (c) 2026-present, the Superbird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Base64.h>
#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/Memory.h>
#include <AK/ScopeGuard.h>
#include <LibCore/EventLoop.h>
#include <stdlib.h>
#include <string.h>
#include <LibWebView/AuthenticatorManager.h>
#include <LibWebView/SuperbirdPasskeyStore.h>

namespace WebView {

static void forget_private_keys(Vector<PublicKeyCredentialSource>& credentials)
{
    for (auto& credential : credentials)
        secure_zero(credential.private_key.data(), credential.private_key.size());
    credentials.clear();
}

class SuperbirdPasskeyBackend final : public PlatformAuthenticatorBackend {
public:
    explicit SuperbirdPasskeyBackend(NonnullOwnPtr<PlatformAuthenticatorBackend> platform)
        : m_platform(move(platform))
    {
        SuperbirdPasskeyStore::the().m_platform = m_platform.ptr();
    }

    virtual ~SuperbirdPasskeyBackend() override
    {
        SuperbirdPasskeyStore::the().m_platform = nullptr;
        for (auto& [id, key] : m_new_private_keys)
            secure_zero(key.data(), key.size());
    }

    static ByteBuffer serialize(PublicKeyCredentialSource const& credential) { return serialize_credential(credential); }
    static Optional<PublicKeyCredentialSource> deserialize(ByteBuffer id, ReadonlyBytes data) { return deserialize_credential(move(id), data); }

    // User verification and opening the storage stay with the platform: Touch ID or the password of the Mac confirms
    // the use of a password manager's passkey too.
    virtual bool can_verify_user() override { return m_platform->can_verify_user(); }
    virtual bool verifies_user_with_pin() const override { return m_platform->verifies_user_with_pin(); }
    virtual u64 verify_user(String const& action, RequestPin request_pin, Function<void(bool)> on_complete) override
    {
        return m_platform->verify_user(action, move(request_pin), move(on_complete));
    }
    virtual void cancel_user_verification(u64 id) override { m_platform->cancel_user_verification(id); }
    virtual u64 open_storage(StorageOpener opener, Function<void()> on_done) override { return m_platform->open_storage(opener, move(on_done)); }
    virtual void cancel_open_storage(u64 id) override { m_platform->cancel_open_storage(id); }
    virtual bool can_keep_credentials() override { return m_platform->can_keep_credentials(); }
    virtual bool can_have_credentials() override
    {
        return m_platform->can_have_credentials() || !SuperbirdPasskeyStore::the().m_external.is_empty();
    }

    virtual Optional<Vector<PublicKeyCredentialSource>> load_credentials() override
    {
        auto credentials = m_platform->load_credentials();
        if (!credentials.has_value())
            return {};
        // NB: A passkey that is in both places is the password manager's: its copy in the platform is about to go.
        for (auto const& external : SuperbirdPasskeyStore::the().m_external) {
            credentials->remove_all_matching([&](auto const& credential) { return credential.id == external.id; });
            credentials->append(external);
        }
        return credentials;
    }

    virtual bool store_credential(PublicKeyCredentialSource const& credential) override
    {
        if (!m_platform->store_credential(credential))
            return false;
        auto& store = SuperbirdPasskeyStore::the();
        auto plain_key = m_new_private_keys.take(credential.id);
        ScopeGuard forget = [&] {
            if (plain_key.has_value())
                secure_zero(plain_key->data(), plain_key->size());
        };
        if (store.m_save_new && store.can_write()) {
            auto copy = credential;
            if (plain_key.has_value())
                copy.private_key = MUST(ByteBuffer::copy(*plain_key));
            if (!copy.private_key.is_empty())
                store.request_write(SuperbirdPasskeyStore::PendingWrite::Kind::Store, copy);
            secure_zero(copy.private_key.data(), copy.private_key.size());
        }
        return true;
    }

    virtual void update_credential(PublicKeyCredentialSource const& credential) override
    {
        // NB: Only when a passkey was last used changes, which the password manager does not need to hear about.
        if (SuperbirdPasskeyStore::the().external_passkey(credential.id).has_value())
            return;
        m_platform->update_credential(credential);
    }

    virtual bool remove_credential(ReadonlyBytes credential_id) override
    {
        auto& store = SuperbirdPasskeyStore::the();
        if (auto external = store.external_passkey(credential_id); external.has_value()) {
            if (!store.can_write())
                return false;
            // NB: The passkey stays out of the mirror until the vault answers, also when the UI pushes the vault
            //     again before then. A vault that does not take the removal gets it back.
            auto removal_id = store.request_write(SuperbirdPasskeyStore::PendingWrite::Kind::Remove, *external);
            for (size_t i = 0; i < store.m_external.size(); ++i) {
                if (store.m_external[i].id.bytes() == credential_id) {
                    store.m_pending_removals.set(removal_id, store.m_external.take(i));
                    break;
                }
            }
            // NB: A copy can still be in the platform, from before the password manager had it.
            (void)m_platform->remove_credential(credential_id);
            return true;
        }
        return m_platform->remove_credential(credential_id);
    }

    virtual Optional<bool> has_credential(ReadonlyBytes credential_id) override
    {
        if (SuperbirdPasskeyStore::the().external_passkey(credential_id).has_value())
            return true;
        return m_platform->has_credential(credential_id);
    }

    virtual bool unprotect_private_key(PublicKeyCredentialSource& credential) override
    {
        if (auto external = SuperbirdPasskeyStore::the().external_passkey(credential.id); external.has_value()) {
            credential.private_key = MUST(ByteBuffer::copy(external->private_key));
            return !credential.private_key.is_empty();
        }
        return m_platform->unprotect_private_key(credential);
    }

    virtual void protect_private_key(PublicKeyCredentialSource& credential) override
    {
        if (SuperbirdPasskeyStore::the().external_passkey(credential.id).has_value())
            return;
        // NB: The manager protects a new credential right before it stores it. The password manager gets the key as
        //     the site made it, not in the form that the platform keeps.
        if (!credential.private_key.is_empty()) {
            if (auto old = m_new_private_keys.take(credential.id); old.has_value())
                secure_zero(old->data(), old->size());
            m_new_private_keys.set(credential.id, MUST(ByteBuffer::copy(credential.private_key)));
        }
        m_platform->protect_private_key(credential);
    }

private:
    NonnullOwnPtr<PlatformAuthenticatorBackend> m_platform;
    HashMap<ByteBuffer, ByteBuffer> m_new_private_keys;
};

#ifdef SUPERBIRD_QA_PASSKEYS
// Only in test builds (-DSUPERBIRD_QA_PASSKEYS=ON), and only when SUPERBIRD_QA_PASSKEYS=1 is set too: a platform that
// keeps its passkeys in memory and confirms the user without asking, so that passkey tests can run in a VM without
// anybody typing the password of the VM. Nothing it keeps survives the process.
class SuperbirdQAPasskeyBackend final : public PlatformAuthenticatorBackend {
public:
    virtual ~SuperbirdQAPasskeyBackend() override { forget_private_keys(m_credentials); }

    virtual bool can_verify_user() override { return true; }
    virtual u64 verify_user(String const&, RequestPin, Function<void(bool)> on_complete) override
    {
        auto id = m_next_id++;
        m_pending.set(id, move(on_complete));
        Core::deferred_invoke([this, id] {
            if (auto on_complete = m_pending.take(id); on_complete.has_value())
                (*on_complete)(true);
        });
        return id;
    }
    virtual void cancel_user_verification(u64 id) override
    {
        if (auto on_complete = m_pending.take(id); on_complete.has_value())
            (*on_complete)(false);
    }

    virtual Optional<Vector<PublicKeyCredentialSource>> load_credentials() override
    {
        Vector<PublicKeyCredentialSource> copies;
        for (auto const& credential : m_credentials)
            copies.append(credential);
        return copies;
    }
    virtual bool store_credential(PublicKeyCredentialSource const& credential) override
    {
        (void)remove_credential(credential.id);
        m_credentials.append(credential);
        return true;
    }
    virtual void update_credential(PublicKeyCredentialSource const& credential) override
    {
        for (auto& existing : m_credentials) {
            if (existing.id == credential.id) {
                existing = credential;
                return;
            }
        }
    }
    virtual bool remove_credential(ReadonlyBytes credential_id) override
    {
        m_credentials.remove_all_matching([&](auto& credential) {
            if (credential.id.bytes() != credential_id)
                return false;
            secure_zero(credential.private_key.data(), credential.private_key.size());
            return true;
        });
        return true;
    }
    virtual Optional<bool> has_credential(ReadonlyBytes credential_id) override
    {
        return m_credentials.contains([&](auto const& credential) { return credential.id.bytes() == credential_id; });
    }

private:
    Vector<PublicKeyCredentialSource> m_credentials;
    HashMap<u64, Function<void(bool)>> m_pending;
    u64 m_next_id { 1 };
};

static bool qa_passkeys_are_on()
{
    auto const* value = getenv("SUPERBIRD_QA_PASSKEYS");
    return value && StringView { value, strlen(value) } == "1"sv;
}
#endif

SuperbirdPasskeyStore& SuperbirdPasskeyStore::the()
{
    static auto& store = *new SuperbirdPasskeyStore;
    return store;
}

OwnPtr<PlatformAuthenticatorBackend> SuperbirdPasskeyStore::wrap(OwnPtr<PlatformAuthenticatorBackend> platform)
{
#ifdef SUPERBIRD_QA_PASSKEYS
    if (qa_passkeys_are_on()) {
        warnln("Superbird: Test passkeys are on. Passkeys stay in memory and nobody is asked to confirm them.");
        platform = make<SuperbirdQAPasskeyBackend>();
    }
#endif
    // NB: Without a platform there is nobody to verify the user, so a password manager's passkeys cannot be used.
    if (!platform)
        return {};
    return make<SuperbirdPasskeyBackend>(platform.release_nonnull());
}

Optional<PublicKeyCredentialSource const&> SuperbirdPasskeyStore::external_passkey(ReadonlyBytes credential_id) const
{
    for (auto const& credential : m_external) {
        if (credential.id.bytes() == credential_id)
            return credential;
    }
    return {};
}

Optional<String> SuperbirdPasskeyStore::password_manager_of(ReadonlyBytes credential_id) const
{
    if (!external_passkey(credential_id).has_value())
        return {};
    return m_external_name;
}

u64 SuperbirdPasskeyStore::request_write(PendingWrite::Kind kind, PublicKeyCredentialSource const& credential)
{
    auto id = m_next_request_id++;
    auto encoded_id = MUST(encode_base64url(credential.id, AK::OmitPadding::Yes));
    JsonObject request;
    request.set("op"sv, kind == PendingWrite::Kind::Store ? "store"sv : "remove"sv);
    request.set("id"sv, encoded_id);
    if (kind == PendingWrite::Kind::Store) {
        auto data = SuperbirdPasskeyBackend::serialize(credential);
        auto value = JsonValue::from_string(StringView { data });
        secure_zero(data.data(), data.size());
        if (value.is_error())
            return 0;
        request.set("credential"sv, value.release_value());
    }
    m_pending_writes.set(id, { kind, MUST(ByteBuffer::copy(credential.id)) });
    auto serialized = request.serialized();
    send_write(id, MUST(ByteBuffer::copy(serialized.bytes())));
    return id;
}

void SuperbirdPasskeyStore::set_external_passkeys(ReadonlyBytes serialized)
{
    Vector<PublicKeyCredentialSource> passkeys;
    bool is_open = false;
    bool save_new = false;
    String name;

    auto value = JsonValue::from_string(StringView { serialized });
    if (!value.is_error() && value.value().is_object()) {
        auto const& object = value.value().as_object();
        is_open = object.get_bool("open"sv).value_or(false);
        save_new = object.get_bool("saveNew"sv).value_or(false);
        if (auto given_name = object.get_string("name"sv); given_name.has_value())
            name = *given_name;
        if (auto list = object.get_array("passkeys"sv); list.has_value()) {
            list->for_each([&](JsonValue const& item) {
                if (!item.is_object())
                    return;
                auto id = item.as_object().get_string("id"sv);
                if (!id.has_value())
                    return;
                auto decoded_id = decode_base64url(*id);
                if (decoded_id.is_error() || decoded_id.value().is_empty())
                    return;
                auto data = item.as_object().serialized();
                auto credential = SuperbirdPasskeyBackend::deserialize(decoded_id.release_value(), data.bytes());
                if (credential.has_value() && Authenticator::is_credential_private_key(credential->private_key)) {
                    // NB: Passkeys that the password manager syncs are backed up by it.
                    credential->backup_eligibility = true;
                    credential->backup_state = true;
                    passkeys.append(credential.release_value());
                } else if (credential.has_value()) {
                    secure_zero(credential->private_key.data(), credential->private_key.size());
                }
            });
        }
    }

    // NB: A closed vault keeps nothing here, not even the passkeys whose removal it has not answered yet. A late
    //     answer then finds nothing to restore, whichever vault is open by then.
    if (!is_open) {
        for (auto& passkey : passkeys)
            secure_zero(passkey.private_key.data(), passkey.private_key.size());
        passkeys.clear();
        for (auto& [request_id, removed] : m_pending_removals)
            secure_zero(removed.private_key.data(), removed.private_key.size());
        m_pending_removals.clear();
    }

    // NB: What the vault holds right now, so that a failed removal only brings back a passkey that is still in it.
    m_vault_ids.clear();
    for (auto const& passkey : passkeys)
        m_vault_ids.append(MUST(ByteBuffer::copy(passkey.id)));

    // NB: A passkey whose removal the vault has not answered yet stays out.
    passkeys.remove_all_matching([&](auto& credential) {
        for (auto const& [request_id, removed] : m_pending_removals) {
            if (removed.id == credential.id) {
                secure_zero(credential.private_key.data(), credential.private_key.size());
                return true;
            }
        }
        return false;
    });
    forget_private_keys(m_external);
    m_external = move(passkeys);
    m_is_external_open = is_open;
    m_save_new = save_new;
    m_external_name = name.is_empty() ? "your password manager"_string : move(name);

    // NB: The platform's copy of a passkey that the password manager now has goes away, now that it is safe there.
    if (m_platform) {
        for (auto const& credential : m_external) {
            for (auto it = m_pending_writes.begin(); it != m_pending_writes.end(); ++it) {
                if (it->value.kind == PendingWrite::Kind::Store && it->value.credential_id == credential.id) {
                    (void)m_platform->remove_credential(credential.id);
                    break;
                }
            }
        }
    }

    AuthenticatorManager::the().reload_platform_credentials();
}

void SuperbirdPasskeyStore::did_write_external_passkey(u64 request_id, bool ok)
{
    auto pending = m_pending_writes.take(request_id);
    if (!pending.has_value())
        return;
    if (pending->kind == PendingWrite::Kind::Remove) {
        auto removed = m_pending_removals.take(request_id);
        if (!removed.has_value())
            return;
        bool still_in_vault = m_vault_ids.contains_slow(removed->id);
        if (ok || !m_is_external_open || !still_in_vault) {
            secure_zero(removed->private_key.data(), removed->private_key.size());
            return;
        }
        // NB: The vault still has the passkey, so it can still sign in, and the authenticator offers it again. The UI
        //     tells the user that it is still there.
        warnln("Superbird: The password manager did not remove a passkey. It is still there.");
        m_external.append(removed.release_value());
        AuthenticatorManager::the().reload_platform_credentials();
        return;
    }
    if (!ok) {
        warnln("Superbird: The password manager did not take a new passkey. It stays on this device.");
        return;
    }
    if (external_passkey(pending->credential_id).has_value() && m_platform)
        (void)m_platform->remove_credential(pending->credential_id);
}

}
