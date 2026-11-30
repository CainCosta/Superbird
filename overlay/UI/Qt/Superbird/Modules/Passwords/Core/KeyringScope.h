/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenCrypto.h>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace Superbird::Passwords {

// OS keyring items (macOS Keychain, Secret Service) are global to the user account, while
// Superbird profiles are separate directories. Every keyring account name is prefixed with a
// random per-profile scope so one profile can never read, overwrite or delete another's keys.

inline std::optional<std::string> generate_keyring_scope()
{
    uint8_t bytes[16] {};
    if (!random_bytes(bytes))
        return std::nullopt;
    static constexpr char HEX[] = "0123456789abcdef";
    std::string scope;
    scope.reserve(32);
    for (auto b : bytes) {
        scope.push_back(HEX[(b >> 4) & 0x0F]);
        scope.push_back(HEX[b & 0x0F]);
    }
    return scope;
}

inline std::string scoped_keyring_account(std::string_view scope, std::string_view account)
{
    std::string out;
    out.reserve(scope.size() + 1 + account.size());
    out.append(scope);
    out.push_back('/');
    out.append(account);
    return out;
}

// The scope is bound to the directory it was created for. A profile that turns up somewhere
// else (copied for testing, or moved) gets a fresh scope, so a copy can't reach the original's
// keyring items. A moved profile re-stores its key on the next passphrase unlock.
inline bool keyring_scope_is_current(
    std::optional<std::string> const& stored_scope,
    std::optional<std::string> const& stored_directory,
    std::string_view current_directory)
{
    return stored_scope.has_value() && !stored_scope->empty()
        && stored_directory.has_value() && *stored_directory == current_directory;
}

}
