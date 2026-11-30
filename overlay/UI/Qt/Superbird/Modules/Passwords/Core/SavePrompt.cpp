/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/SavePrompt.h>

#include <algorithm>
#include <functional>

namespace Superbird::Passwords {

SaveTargetPreference parse_save_target_preference(std::string_view value)
{
    if (value == "local_vault")
        return SaveTargetPreference::LocalVault;
    if (value == "bitwarden")
        return SaveTargetPreference::Bitwarden;
    if (value == "onepassword")
        return SaveTargetPreference::OnePassword;
    return SaveTargetPreference::Auto;
}

static std::optional<ProviderKind> preferred_kind(SaveTargetPreference preference)
{
    switch (preference) {
    case SaveTargetPreference::Auto:
        return std::nullopt;
    case SaveTargetPreference::LocalVault:
        return ProviderKind::LocalVault;
    case SaveTargetPreference::Bitwarden:
        return ProviderKind::Bitwarden;
    case SaveTargetPreference::OnePassword:
        return ProviderKind::OnePassword;
    }
    return std::nullopt;
}

static bool is_unlocked(ProviderState state)
{
    return state == ProviderState::Unlocked || state == ProviderState::Syncing;
}

static bool can_unlock(ProviderState state)
{
    return state == ProviderState::Locked || state == ProviderState::Unlocking;
}

std::vector<SaveTarget> save_targets(SaveTargetPreference preference, std::vector<SaveProviderSnapshot> const& enabled_providers)
{
    struct Ranked {
        SaveTarget target;
        int rank { 0 };
        size_t order { 0 };
    };
    std::vector<Ranked> ranked;
    auto preferred = preferred_kind(preference);

    for (size_t i = 0; i < enabled_providers.size(); ++i) {
        auto const& p = enabled_providers[i];
        if (!p.can_create)
            continue;
        bool unlocked = is_unlocked(p.state);
        if (!unlocked && !can_unlock(p.state))
            continue;

        // The provider the user picked comes first, then one that's open and already keeps a login for this site,
        // then any open one, then one that's set up but locked.
        int rank = 3;
        if (preferred && p.kind == *preferred)
            rank = 0;
        else if (unlocked && p.has_site_login)
            rank = 1;
        else if (unlocked)
            rank = 2;
        ranked.push_back({ { p.kind, !unlocked }, rank, i });
    }

    std::stable_sort(ranked.begin(), ranked.end(), [](Ranked const& a, Ranked const& b) {
        if (a.rank != b.rank)
            return a.rank < b.rank;
        return a.order < b.order;
    });

    std::vector<SaveTarget> targets;
    targets.reserve(ranked.size());
    for (auto const& r : ranked)
        targets.push_back(r.target);
    return targets;
}

void SignInMemory::remember_username(std::string const& host, std::string const& username, int64_t now)
{
    if (host.empty() || username.empty())
        return;
    m_usernames[host] = { username, now };
}

std::optional<std::string> SignInMemory::username_for(std::string const& host, int64_t now) const
{
    auto it = m_usernames.find(host);
    if (it == m_usernames.end())
        return std::nullopt;
    if (now - it->second.at > username_lifetime_seconds || now < it->second.at)
        return std::nullopt;
    return it->second.username;
}

bool SignInMemory::is_repeat(std::string const& host, std::string const& username, std::string const& password, int64_t now)
{
    // Only a fingerprint of the password stays behind, and only to tell one report from the next.
    auto fingerprint = static_cast<uint64_t>(std::hash<std::string> {}(password));
    if (m_last_reported.has_value()) {
        auto const& last = *m_last_reported;
        if (last.host == host && last.username == username && last.password_fingerprint == fingerprint
            && now >= last.at && now - last.at <= duplicate_window_seconds)
            return true;
    }
    m_last_reported = Reported { host, username, fingerprint, now };
    return false;
}

void SignInMemory::clear()
{
    m_usernames.clear();
    m_last_reported.reset();
}

}
