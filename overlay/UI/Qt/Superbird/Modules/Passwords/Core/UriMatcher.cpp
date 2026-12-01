/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Passwords/Core/SharedCredentials.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/UriMatcher.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <regex.h>
#include <string>

namespace Superbird::Passwords {

namespace {

UriMatcher::RegistrableDomainResolver& custom_resolver()
{
    static UriMatcher::RegistrableDomainResolver resolver;
    return resolver;
}

std::string ascii_lower(std::string_view input)
{
    std::string out;
    out.reserve(input.size());
    for (char c : input)
        out.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    return out;
}

std::string_view trim(std::string_view s)
{
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
        s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
        s.remove_suffix(1);
    return s;
}

// Common multi-label public suffixes used as fallback when no libpsl resolver is registered (e.g., standalone unit tests).
bool is_known_multipart_public_suffix(std::string_view two_labels)
{
    static constexpr std::array<std::string_view, 32> SUFFIXES = {
        "co.uk", "org.uk", "ac.uk", "gov.uk", "me.uk", "net.uk",
        "com.au", "net.au", "org.au", "edu.au", "gov.au",
        "co.jp", "ne.jp", "or.jp", "ac.jp", "go.jp",
        "com.br", "net.br", "org.br", "gov.br",
        "co.nz", "net.nz", "org.nz",
        "co.in", "net.in", "org.in",
        "com.mx", "com.cn", "com.sg", "com.tw",
        "co.za", "github.io",
    };
    return std::find(SUFFIXES.begin(), SUFFIXES.end(), two_labels) != SUFFIXES.end();
}

// Below every rule match of the page's own site.
constexpr int SHARED_SITE_RANK = 50;

bool is_web_scheme(std::string_view scheme)
{
    return scheme == "http" || scheme == "https";
}

// The host a rule is for, or the rule as typed when it isn't a URL (an app id, say).
std::string rule_host(std::string_view uri)
{
    if (auto parsed = UriMatcher::parse_url(uri))
        return parsed->host;
    return ascii_lower(trim(uri));
}

int base_rank_for_type(UriMatchType type)
{
    switch (type) {
    case UriMatchType::Exact:
        return 400;
    case UriMatchType::StartsWith:
        return 300;
    case UriMatchType::Host:
        return 200;
    case UriMatchType::RegularExpression:
        return 150;
    case UriMatchType::BaseDomain:
        return 100;
    case UriMatchType::Never:
        return 0;
    }
    return 0;
}

// A login with its sort key, and its name lowercased once rather than in every comparison.
struct Scored {
    CredentialSummary summary;
    int score { 0 };
    std::string lower_name;

    static Scored of(CredentialSummary const& summary, int score) { return { summary, score, ascii_lower(summary.name) }; }
};

std::vector<CredentialSummary> summaries_of(std::vector<Scored>&& scored)
{
    std::vector<CredentialSummary> out;
    out.reserve(scored.size());
    for (auto& s : scored)
        out.push_back(std::move(s.summary));
    return out;
}

} // namespace

uint16_t ParsedUrl::effective_port() const
{
    if (port.has_value())
        return *port;
    if (scheme == "https")
        return 443;
    if (scheme == "http")
        return 80;
    return 0;
}

void UriMatcher::set_registrable_domain_resolver(RegistrableDomainResolver resolver)
{
    custom_resolver() = std::move(resolver);
}

bool UriMatcher::is_ip_address(std::string_view host)
{
    if (host.empty())
        return false;
    if (host.front() == '[' && host.back() == ']')
        return true;
    if (host.find(':') != std::string_view::npos)
        return true;

    int dots = 0;
    int octet = 0;
    int digits = 0;
    for (char c : host) {
        if (c == '.') {
            if (digits == 0 || octet > 255)
                return false;
            ++dots;
            octet = 0;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            octet = octet * 10 + (c - '0');
            ++digits;
            if (digits > 3 || octet > 255)
                return false;
        } else {
            return false;
        }
    }
    return dots == 3 && digits > 0 && octet <= 255;
}

std::optional<ParsedUrl> UriMatcher::parse_url(std::string_view raw_url)
{
    auto s = trim(raw_url);
    if (s.empty())
        return std::nullopt;

    std::string owned;
    auto scheme_pos = s.find("://");
    if (scheme_pos == std::string_view::npos) {
        // Bare domain like "github.com" or "example.com/login" — treat as https:// for URI rules.
        if (s.find(':') != std::string_view::npos && s.find('/') == std::string_view::npos) {
            // Could be host:port (like localhost:8080) or non-http scheme (like androidapp:// or mailto:).
            auto colon = s.find(':');
            auto after = s.substr(colon + 1);
            bool all_digits = !after.empty() && std::all_of(after.begin(), after.end(), [](char c) { return c >= '0' && c <= '9'; });
            if (!all_digits)
                return std::nullopt;
        }
        owned = "https://" + std::string(s);
        s = owned;
        scheme_pos = 5;
    }

    ParsedUrl out;
    out.scheme = ascii_lower(s.substr(0, scheme_pos));
    auto rest = s.substr(scheme_pos + 3);
    if (rest.empty())
        return std::nullopt;

    // Split authority vs path/query/fragment.
    size_t path_start = rest.find_first_of("/?#");
    std::string_view authority = (path_start == std::string_view::npos) ? rest : rest.substr(0, path_start);
    std::string_view remainder = (path_start == std::string_view::npos) ? std::string_view {} : rest.substr(path_start);

    // Strip userinfo if present.
    if (auto at = authority.rfind('@'); at != std::string_view::npos)
        authority = authority.substr(at + 1);
    if (authority.empty())
        return std::nullopt;

    std::string_view host_part = authority;
    std::string_view port_part;
    if (authority.front() == '[') {
        auto close_bracket = authority.find(']');
        if (close_bracket == std::string_view::npos)
            return std::nullopt;
        host_part = authority.substr(0, close_bracket + 1);
        if (close_bracket + 1 < authority.size()) {
            if (authority[close_bracket + 1] != ':')
                return std::nullopt;
            port_part = authority.substr(close_bracket + 2);
        }
    } else if (auto colon = authority.rfind(':'); colon != std::string_view::npos) {
        host_part = authority.substr(0, colon);
        port_part = authority.substr(colon + 1);
    }

    out.host = ascii_lower(host_part);
    while (!out.host.empty() && out.host.back() == '.')
        out.host.pop_back();
    if (out.host.empty())
        return std::nullopt;

    if (!port_part.empty()) {
        uint32_t p = 0;
        for (char c : port_part) {
            if (c < '0' || c > '9')
                return std::nullopt;
            p = p * 10 + static_cast<uint32_t>(c - '0');
            if (p > 65535)
                return std::nullopt;
        }
        if (p == 0)
            return std::nullopt;
        out.port = static_cast<uint16_t>(p);
    }

    if (remainder.empty()) {
        out.path = "/";
    } else if (remainder.front() != '/') {
        out.path = "/" + std::string(remainder);
    } else {
        out.path = std::string(remainder);
    }

    out.normalized = out.scheme + "://" + out.host;
    if (out.port.has_value()) {
        bool is_default = (out.scheme == "https" && *out.port == 443) || (out.scheme == "http" && *out.port == 80);
        if (!is_default)
            out.normalized += ":" + std::to_string(*out.port);
    }
    out.normalized += out.path;
    return out;
}

std::string UriMatcher::registrable_domain(std::string_view host)
{
    auto lower = ascii_lower(host);
    while (!lower.empty() && lower.back() == '.')
        lower.pop_back();
    if (lower.empty() || is_ip_address(lower) || lower == "localhost")
        return lower;

    if (auto& resolver = custom_resolver()) {
        if (auto resolved = resolver(lower); resolved.has_value() && !resolved->empty())
            return ascii_lower(*resolved);
    }

    std::vector<std::string_view> labels;
    size_t pos = 0;
    while (pos <= lower.size()) {
        auto dot = lower.find('.', pos);
        if (dot == std::string::npos) {
            labels.push_back(std::string_view(lower).substr(pos));
            break;
        }
        labels.push_back(std::string_view(lower).substr(pos, dot - pos));
        pos = dot + 1;
    }

    if (labels.size() <= 2)
        return lower;

    std::string last_two = std::string(labels[labels.size() - 2]) + "." + std::string(labels[labels.size() - 1]);
    if (is_known_multipart_public_suffix(last_two))
        return std::string(labels[labels.size() - 3]) + "." + last_two;
    return last_two;
}

bool UriMatcher::is_autofillable_url(std::string_view raw_url)
{
    auto parsed = parse_url(raw_url);
    return parsed && is_web_scheme(parsed->scheme);
}

UriMatchResult UriMatcher::match_rule(std::string_view page_url, UriRule const& rule)
{
    if (rule.match_type == UriMatchType::Never || rule.uri.empty())
        return {};

    auto page = parse_url(page_url);
    if (!page)
        return {};

    switch (rule.match_type) {
    case UriMatchType::Never:
        return {};

    case UriMatchType::RegularExpression: {
        // Bound regex length to avoid pathological compilation; use POSIX ERE (zero C++ exceptions).
        if (rule.uri.size() > 512)
            return {};
        regex_t re {};
        if (regcomp(&re, rule.uri.c_str(), REG_EXTENDED | REG_ICASE | REG_NOSUB) != 0)
            return {};
        std::string raw_str(page_url);
        bool matched = (regexec(&re, raw_str.c_str(), 0, nullptr, 0) == 0)
            || (regexec(&re, page->normalized.c_str(), 0, nullptr, 0) == 0);
        regfree(&re);
        if (matched)
            return { true, base_rank_for_type(UriMatchType::RegularExpression), UriMatchType::RegularExpression };
        return {};
    }

    case UriMatchType::StartsWith: {
        auto rule_parsed = parse_url(rule.uri);
        std::string prefix = rule_parsed ? rule_parsed->normalized : std::string(trim(rule.uri));
        auto raw_trimmed = trim(rule.uri);
        if (page->normalized.starts_with(prefix) || page_url.starts_with(raw_trimmed))
            return { true, base_rank_for_type(UriMatchType::StartsWith), UriMatchType::StartsWith };
        return {};
    }

    case UriMatchType::Exact: {
        auto rule_parsed = parse_url(rule.uri);
        if (rule_parsed && page->normalized == rule_parsed->normalized)
            return { true, base_rank_for_type(UriMatchType::Exact), UriMatchType::Exact };
        if (trim(page_url) == trim(rule.uri))
            return { true, base_rank_for_type(UriMatchType::Exact), UriMatchType::Exact };
        return {};
    }

    case UriMatchType::Host: {
        auto rule_parsed = parse_url(rule.uri);
        if (!rule_parsed)
            return {};
        if (page->host != rule_parsed->host)
            return {};
        if (rule_parsed->port.has_value() && page->effective_port() != rule_parsed->effective_port())
            return {};
        return { true, base_rank_for_type(UriMatchType::Host), UriMatchType::Host };
    }

    case UriMatchType::BaseDomain: {
        auto rule_parsed = parse_url(rule.uri);
        if (!rule_parsed)
            return {};
        // Only allow http/https cross-matching when both are web schemes, otherwise require same scheme.
        bool both_web = is_web_scheme(page->scheme) && is_web_scheme(rule_parsed->scheme);
        if (!both_web && page->scheme != rule_parsed->scheme)
            return {};

        auto page_domain = registrable_domain(page->host);
        auto rule_domain = registrable_domain(rule_parsed->host);
        if (page_domain.empty() || page_domain != rule_domain)
            return {};

        // Slightly boost exact-host matches within BaseDomain tier.
        int rank = base_rank_for_type(UriMatchType::BaseDomain);
        if (page->host == rule_parsed->host)
            rank += 10;
        return { true, rank, UriMatchType::BaseDomain };
    }
    }
    return {};
}

UriMatchResult UriMatcher::match_credential(std::string_view page_url, CredentialSummary const& credential)
{
    UriMatchResult best;
    for (auto const& rule : credential.uris) {
        auto res = match_rule(page_url, rule);
        if (res.matched && (!best.matched || res.rank > best.rank))
            best = res;
    }
    if (best.matched)
        return best;

    // No rule matches the page's own site. A login saved for a site that signs in with the same account (live.com
    // for outlook.com) is still offered, for the default "base domain" rules only: a host, prefix, exact or regex
    // rule says the login belongs to that one place.
    // Only on https pages: on plain http a network attacker could pose as outlook.com and be offered the live.com
    // login, which widens the http risk from one site to a whole account family.
    auto page = parse_url(page_url);
    if (!page || page->scheme != "https" || is_ip_address(page->host))
        return best;
    for (auto const& rule : credential.uris) {
        if (rule.match_type != UriMatchType::BaseDomain)
            continue;
        auto parsed = parse_url(rule.uri);
        if (!parsed || !is_web_scheme(parsed->scheme))
            continue;
        if (SharedCredentials::can_offer(parsed->host, page->host)) {
            best.matched = true;
            best.rank = SHARED_SITE_RANK;
            best.matched_type = UriMatchType::BaseDomain;
            best.shared_site = true;
            best.shared_from_site = registrable_domain(parsed->host);
            return best;
        }
    }
    return best;
}

std::vector<CredentialSummary> UriMatcher::filter_and_rank(
    std::string_view page_url,
    std::vector<CredentialSummary> const& credentials)
{
    std::vector<Scored> matches;
    for (auto const& cred : credentials) {
        auto res = match_credential(page_url, cred);
        if (!res.matched)
            continue;
        int score = res.rank * 10 + (cred.favorite ? 5 : 0);
        matches.push_back(Scored::of(cred, score));
        matches.back().summary.shared_from_site = res.shared_site ? res.shared_from_site : std::string {};
    }

    std::stable_sort(matches.begin(), matches.end(), [](Scored const& a, Scored const& b) {
        if (a.score != b.score)
            return a.score > b.score;
        return a.lower_name < b.lower_name;
    });
    return summaries_of(std::move(matches));
}

std::vector<CredentialSummary> UriMatcher::search(
    std::string_view query,
    std::vector<CredentialSummary> const& credentials)
{
    auto q = ascii_lower(trim(query));
    if (q.empty()) {
        std::vector<Scored> all;
        all.reserve(credentials.size());
        for (auto const& cred : credentials)
            all.push_back(Scored::of(cred, 0));
        std::stable_sort(all.begin(), all.end(), [](Scored const& a, Scored const& b) {
            if (a.summary.favorite != b.summary.favorite)
                return a.summary.favorite > b.summary.favorite;
            return a.lower_name < b.lower_name;
        });
        return summaries_of(std::move(all));
    }

    // The username is never searched: "outlook" is about the Outlook login, not every login whose username is an
    // @outlook.com address.
    enum Tier {
        NameStart = 4,  // a word of the name starts with the query
        Name = 3,       // the name contains it
        Site = 2,       // a site's host contains it
        SiteFamily = 1, // a site shares logins with sites the query names ("outlook" -> live.com)
    };
    auto families = SharedCredentials::entries_named_by(q);

    std::vector<Scored> matches;
    for (auto const& cred : credentials) {
        int tier = 0;
        auto name = ascii_lower(cred.name);
        if (auto at = name.find(q); at != std::string::npos) {
            tier = Name;
            for (; at != std::string::npos; at = name.find(q, at + 1)) {
                if (at == 0 || !std::isalnum(static_cast<unsigned char>(name[at - 1]))) {
                    tier = NameStart;
                    break;
                }
            }
        }
        for (auto const& rule : cred.uris) {
            if (tier >= Site)
                break;
            // "Never" only keeps a login from autofill; searching still finds it by its sites.
            auto host = rule_host(rule.uri);
            if (host.find(q) != std::string::npos) {
                tier = Site;
                break;
            }
            if (tier < SiteFamily) {
                for (auto family : families) {
                    if (SharedCredentials::host_in_entry(host, family)) {
                        tier = SiteFamily;
                        break;
                    }
                }
            }
        }
        if (tier > 0)
            matches.push_back({ cred, tier, std::move(name) });
    }

    std::stable_sort(matches.begin(), matches.end(), [](Scored const& a, Scored const& b) {
        if (a.score != b.score)
            return a.score > b.score;
        if (a.summary.favorite != b.summary.favorite)
            return a.summary.favorite > b.summary.favorite;
        return a.lower_name < b.lower_name;
    });
    return summaries_of(std::move(matches));
}

}
