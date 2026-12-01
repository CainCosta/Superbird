/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace Superbird::Passwords {

// Sites that sign in with the same account, so a login saved on one is offered on the others: live.com and
// outlook.com (Microsoft), gmail.com and youtube.com (Google), and Apple's password-manager-resources list.
struct SharedCredentialEntry {
    enum class Kind : uint8_t {
        Shared, // every domain shares its logins with every other
        OneWay, // logins saved on `domains` may be offered on `to`, not the other way round
    };

    std::string_view name; // e.g. "Microsoft"; empty for entries from Apple's list
    Kind kind { Kind::Shared };
    std::span<std::string_view const> domains;
    std::span<std::string_view const> to;
};

// The generated table (SharedCredentialsData.cpp).
std::span<SharedCredentialEntry const> shared_credential_entries();

class SharedCredentials {
public:
    // Whether a login saved for `saved_host` may be offered on `page_host` because the two sites share logins.
    // A host belongs to an entry when it is one of its domains or a subdomain of one (login.live.com is live.com).
    static bool can_offer(std::string_view saved_host, std::string_view page_host);

    // Entries a search query names: the entry's name or one of its domains starts with the query
    // ("outlook" names Microsoft, "gmail" names Google). Queries under three letters name none.
    static std::vector<size_t> entries_named_by(std::string_view query);

    static bool host_in_entry(std::string_view host, size_t entry);
};

}
