/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace Superbird::Boosts {

// The most CSS one Boost may hold. Larger styles are refused rather than cut short.
inline constexpr size_t MAXIMUM_CSS_BYTES = 256 * 1024;

// A Boost applies to the sites its pattern names: a host ("news.ycombinator.com"), or a domain and all its subdomains
// ("*.ycombinator.com"). The page side (Web::Page::site_user_style_for) matches documents the same way.
//
// Normalizes what a user or an AI app typed into a pattern: lowercased and trimmed, with a pasted address cut down to
// its host. Returns nothing for anything that isn't a usable pattern, including wildcards over a whole top-level domain
// ("*.com") and hosts with characters a hostname can't have.
std::optional<std::string> normalize_site_pattern(std::string_view input);

// Whether a normalized pattern applies to a host (lowercase, as a URL serializes it).
bool site_pattern_matches(std::string_view pattern, std::string_view host);

// The pattern "this site" means for a host: the host itself, or for a www. host the domain and its subdomains, since
// sites usually serve the same pages from both.
std::string default_site_pattern_for_host(std::string_view host);

// The host of an http(s) address, lowercased, or nothing for other addresses.
std::optional<std::string> host_of_web_address(std::string_view address);

}
