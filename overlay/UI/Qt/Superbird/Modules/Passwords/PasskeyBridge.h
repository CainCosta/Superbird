/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteBuffer.h>
#include <AK/Types.h>

#include <QObject>

namespace Superbird::Passwords {

class PasswordManagerService;

// Hands the passkeys of the unlocked Bitwarden vault to the browser's built-in authenticator in the Hub, and writes
// the passkeys that the authenticator makes or removes back to the vault. See docs/design/proposal-passkeys.md.
class PasskeyBridge final : public QObject {
    Q_OBJECT

public:
    explicit PasskeyBridge(PasswordManagerService&);

    // Sends the vault's passkeys again, or none while they may not be used.
    void push();

private:
    void handle_write(u64 request_id, ByteBuffer request);
    bool passkeys_are_on() const;
    bool saving_is_on() const;

    PasswordManagerService& m_service;
    QByteArray m_last_pushed_digest;
};

}
