/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/SharedCredentials.h>

#include <algorithm>
#include <cctype>
#include <string>
#include <unordered_map>

namespace Superbird::Passwords {

namespace {

struct Membership {
    size_t entry;
    bool in_to; // OneWay entries: the host is a `to` domain
};

using Index = std::unordered_map<std::string_view, std::vector<Membership>>;

Index const& index()
{
    // Built once and never destroyed (no exit-time destructor).
    static Index const* s_index = [] {
        auto* index = new Index;
        auto entries = shared_credential_entries();
        for (size_t i = 0; i < entries.size(); ++i) {
            for (auto domain : entries[i].domains)
                (*index)[domain].push_back({ i, false });
            for (auto domain : entries[i].to)
                (*index)[domain].push_back({ i, true });
        }
        return index;
    }();
    return *s_index;
}

std::string normalize(std::string_view host)
{
    std::string out;
    out.reserve(host.size());
    for (char c : host)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    while (!out.empty() && out.back() == '.')
        out.pop_back();
    return out;
}

// Every entry the host or one of its parent domains is listed in.
std::vector<Membership> memberships(std::string_view raw_host)
{
    std::vector<Membership> out;
    auto host = normalize(raw_host);
    std::string_view rest = host;
    auto const& idx = index();
    while (!rest.empty()) {
        if (auto it = idx.find(rest); it != idx.end())
            out.insert(out.end(), it->second.begin(), it->second.end());
        auto dot = rest.find('.');
        if (dot == std::string_view::npos)
            break;
        rest.remove_prefix(dot + 1);
    }
    return out;
}

}

bool SharedCredentials::can_offer(std::string_view saved_host, std::string_view page_host)
{
    if (saved_host.empty() || page_host.empty())
        return false;
    auto saved = memberships(saved_host);
    if (saved.empty())
        return false;
    auto page = memberships(page_host);
    auto entries = shared_credential_entries();
    for (auto const& s : saved) {
        for (auto const& p : page) {
            if (s.entry != p.entry)
                continue;
            if (entries[s.entry].kind == SharedCredentialEntry::Kind::Shared)
                return true;
            if (!s.in_to && p.in_to)
                return true;
        }
    }
    return false;
}

std::vector<size_t> SharedCredentials::entries_named_by(std::string_view raw_query)
{
    std::vector<size_t> out;
    auto query = normalize(raw_query);
    if (query.size() < 3)
        return out;

    auto entries = shared_credential_entries();
    for (size_t i = 0; i < entries.size(); ++i) {
        auto const& entry = entries[i];
        bool named = normalize(entry.name).starts_with(query);
        auto starts = [&](std::string_view domain) { return domain.starts_with(query); };
        named = named || std::any_of(entry.domains.begin(), entry.domains.end(), starts)
            || std::any_of(entry.to.begin(), entry.to.end(), starts);
        if (named)
            out.push_back(i);
    }
    return out;
}

bool SharedCredentials::host_in_entry(std::string_view host, size_t entry)
{
    auto list = memberships(host);
    return std::any_of(list.begin(), list.end(), [&](Membership const& m) { return m.entry == entry; });
}

}
