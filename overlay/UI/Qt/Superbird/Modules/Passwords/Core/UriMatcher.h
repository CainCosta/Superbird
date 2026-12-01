/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Passwords {

struct ParsedUrl {
    std::string scheme;
    std::string host;
    std::optional<uint16_t> port;
    std::string path;
    std::string normalized; // scheme://host[:port]/path...

    bool is_valid() const { return !scheme.empty() && !host.empty(); }
    uint16_t effective_port() const;
};

struct UriMatchResult {
    bool matched { false };
    int rank { 0 };
    UriMatchType matched_type { UriMatchType::Never };
    // The match came from a site that shares logins with the page (SharedCredentials), not the page's own site.
    // shared_from_site is the registrable domain the login was saved for.
    bool shared_site { false };
    std::string shared_from_site {};
};

class UriMatcher {
public:
    using RegistrableDomainResolver = std::function<std::optional<std::string>(std::string_view host)>;

    // Allows the browser runtime to plug in LibURL / libpsl registrable_domain().
    static void set_registrable_domain_resolver(RegistrableDomainResolver resolver);

    static std::optional<ParsedUrl> parse_url(std::string_view raw_url);
    static std::string registrable_domain(std::string_view host);
    static bool is_ip_address(std::string_view host);
    static bool is_autofillable_url(std::string_view raw_url);

    static UriMatchResult match_rule(std::string_view page_url, UriRule const& rule);
    static UriMatchResult match_credential(std::string_view page_url, CredentialSummary const& credential);

    // Returns matching credentials sorted by match quality (Exact > StartsWith > Host > Regex > BaseDomain >
    // shared site), with favorites boosted within the same tier and name tie-breaking. A login matched only through
    // a site that shares its accounts with the page (BaseDomain rules only) carries that site in shared_from_site.
    static std::vector<CredentialSummary> filter_and_rank(
        std::string_view page_url,
        std::vector<CredentialSummary> const& credentials);

    // Case-insensitive search by what the login is for, never by its username: the item's name, its sites' hosts,
    // and the family of sites a query names ("outlook" finds a login saved for live.com). Name matches rank first,
    // then site matches, then family matches; favorites first within each.
    static std::vector<CredentialSummary> search(
        std::string_view query,
        std::vector<CredentialSummary> const& credentials);
};

}
