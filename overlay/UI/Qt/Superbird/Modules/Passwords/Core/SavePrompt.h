/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Passwords {

// Which password manager a login the user just signed in with is offered to.
enum class SaveTargetPreference : uint8_t {
    // The one the user is signed in to (unlocked), preferring one that already keeps a login for the site; then one
    // that's set up but locked.
    Auto = 0,
    LocalVault = 1,
    Bitwarden = 2,
    OnePassword = 3,
};

SaveTargetPreference parse_save_target_preference(std::string_view);

struct SaveProviderSnapshot {
    ProviderKind kind { ProviderKind::LocalVault };
    ProviderState state { ProviderState::Unconfigured };
    bool can_create { false };
    bool has_site_login { false };
};

struct SaveTarget {
    ProviderKind kind { ProviderKind::LocalVault };
    bool needs_unlock { false };
    bool operator==(SaveTarget const&) const = default;
};

// The password managers a new login can go to, best first. The first one is what the save bar offers; the rest
// are behind its "Choose Provider…" menu. A provider that isn't set up, or can't add logins, is left out.
std::vector<SaveTarget> save_targets(SaveTargetPreference, std::vector<SaveProviderSnapshot> const& enabled_providers);

// What one tab remembers between the steps of a sign-in.
class SignInMemory {
public:
    static constexpr int64_t username_lifetime_seconds = 5 * 60;
    static constexpr int64_t duplicate_window_seconds = 30;

    // The first step of a two-step sign-in sends a username alone.
    void remember_username(std::string const& host, std::string const& username, int64_t now);
    std::optional<std::string> username_for(std::string const& host, int64_t now) const;

    // A page reports the same login more than once: on submit, then as it navigates away from the filled field.
    // Returns true for a login this tab reported within the last half minute, and records it otherwise.
    bool is_repeat(std::string const& host, std::string const& username, std::string const& password, int64_t now);

    void clear();

private:
    struct Remembered {
        std::string username;
        int64_t at { 0 };
    };
    std::map<std::string, Remembered> m_usernames;

    struct Reported {
        std::string host;
        std::string username;
        uint64_t password_fingerprint { 0 };
        int64_t at { 0 };
    };
    std::optional<Reported> m_last_reported;
};

}
