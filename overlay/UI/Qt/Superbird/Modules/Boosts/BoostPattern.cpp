/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/Boosts/BoostPattern.h>

#include <algorithm>

namespace Superbird::Boosts {

static constexpr size_t MAXIMUM_HOST_BYTES = 253;

static std::string lowercase_trimmed(std::string_view input)
{
    auto is_space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (!input.empty() && is_space(input.front()))
        input.remove_prefix(1);
    while (!input.empty() && is_space(input.back()))
        input.remove_suffix(1);
    std::string result(input);
    std::transform(result.begin(), result.end(), result.begin(), [](unsigned char c) {
        return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    });
    return result;
}

static bool starts_with(std::string_view text, std::string_view prefix)
{
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

static bool is_valid_host(std::string_view host)
{
    if (host.empty() || host.size() > MAXIMUM_HOST_BYTES || host.front() == '.' || host.back() == '.' || host.front() == '-')
        return false;
    char previous = 0;
    for (char c : host) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '.' || c == '_';
        if (!ok || (c == '.' && previous == '.'))
            return false;
        previous = c;
    }
    return true;
}

std::optional<std::string> host_of_web_address(std::string_view address)
{
    auto text = lowercase_trimmed(address);
    std::string_view rest = text;
    if (starts_with(rest, "https://"))
        rest.remove_prefix(8);
    else if (starts_with(rest, "http://"))
        rest.remove_prefix(7);
    else
        return {};

    auto end = rest.find_first_of("/?#");
    if (end != std::string_view::npos)
        rest = rest.substr(0, end);
    if (auto at = rest.rfind('@'); at != std::string_view::npos)
        rest.remove_prefix(at + 1);
    if (auto colon = rest.rfind(':'); colon != std::string_view::npos)
        rest = rest.substr(0, colon);
    if (!is_valid_host(rest))
        return {};
    return std::string(rest);
}

std::optional<std::string> normalize_site_pattern(std::string_view input)
{
    auto text = lowercase_trimmed(input);
    if (starts_with(text, "http://") || starts_with(text, "https://")) {
        auto host = host_of_web_address(text);
        if (!host.has_value())
            return {};
        return default_site_pattern_for_host(*host);
    }

    // A trailing slash or path someone typed after a bare host goes.
    if (auto end = text.find_first_of("/?#"); end != std::string::npos)
        text.resize(end);

    if (starts_with(text, "*.")) {
        auto domain = std::string_view(text).substr(2);
        // "*.com" would restyle a whole top-level domain.
        if (!is_valid_host(domain) || domain.find('.') == std::string_view::npos)
            return {};
        return text;
    }

    if (!is_valid_host(text))
        return {};
    return text;
}

bool site_pattern_matches(std::string_view pattern, std::string_view host)
{
    if (starts_with(pattern, "*.")) {
        auto domain = pattern.substr(2);
        if (host == domain)
            return true;
        return host.size() > domain.size() + 1 && host.substr(host.size() - domain.size()) == domain && host[host.size() - domain.size() - 1] == '.';
    }
    return pattern == host;
}

std::string default_site_pattern_for_host(std::string_view host)
{
    if (starts_with(host, "www.") && host.find('.', 4) != std::string_view::npos)
        return "*." + std::string(host.substr(4));
    return std::string(host);
}

}
