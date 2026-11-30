/*
 * Copyright (c) 2026-present, the Superbird developers.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/OwnPtr.h>
#include <AK/String.h>
#include <AK/Vector.h>
#include <LibWebView/Forward.h>
#include <LibWebView/PlatformAuthenticatorBackend.h>

namespace WebView {

// Passkeys that a password manager in the UI process keeps (Bitwarden), next to those of the platform.
//
// The UI pushes the password manager's passkeys here whenever they change (unlock, sync, lock, a write). The built-in
// authenticator then offers both. A new passkey always goes into the platform first, which answers at once, and is
// then copied to the password manager. Once the password manager has it, the platform's copy goes away. A passkey is
// thus never only in a write that may still fail. See docs/design/proposal-passkeys.md.
class WEBVIEW_API SuperbirdPasskeyStore {
public:
    static SuperbirdPasskeyStore& the();

    // Puts the store between the built-in authenticator and the platform. Nothing changes while the UI pushes no
    // passkeys and does not ask for new ones.
    static OwnPtr<PlatformAuthenticatorBackend> wrap(OwnPtr<PlatformAuthenticatorBackend>);

    // From the UI: `{"open": bool, "saveNew": bool, "name": "Bitwarden", "passkeys": [{"id": base64url, ...the
    // platform's credential JSON}]}`.
    void set_external_passkeys(ReadonlyBytes serialized);
    // From the UI: the answer to a write that this store asked for.
    void did_write_external_passkey(u64 request_id, bool ok);

    // The name of the password manager that keeps the passkey, if one does, for the settings page.
    Optional<String> password_manager_of(ReadonlyBytes credential_id) const;

    // To the UI: `{"op": "store" | "remove", "id": base64url, "credential": {...}}`.
    Function<void(u64 request_id, ByteBuffer request)> send_write;

private:
    friend class SuperbirdPasskeyBackend;

    struct PendingWrite {
        enum class Kind : u8 {
            Store,
            Remove,
        };
        Kind kind;
        ByteBuffer credential_id;
    };

    Optional<PublicKeyCredentialSource const&> external_passkey(ReadonlyBytes credential_id) const;
    bool can_write() const { return m_is_external_open && static_cast<bool>(send_write); }
    u64 request_write(PendingWrite::Kind, PublicKeyCredentialSource const&);

    PlatformAuthenticatorBackend* m_platform { nullptr };
    Vector<PublicKeyCredentialSource> m_external;
    bool m_is_external_open { false };
    String m_external_name;
    bool m_save_new { false };
    u64 m_next_request_id { 1 };
    HashMap<u64, PendingWrite> m_pending_writes;
    // The passkeys that the vault was asked to remove, by the ID of the request, until it answers.
    HashMap<u64, PublicKeyCredentialSource> m_pending_removals;
    // The IDs of the passkeys in the vault's last push, including those hidden by a pending removal.
    Vector<ByteBuffer> m_vault_ids;
};

}
