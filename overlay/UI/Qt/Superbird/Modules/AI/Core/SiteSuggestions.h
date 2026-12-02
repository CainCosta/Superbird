/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <array>
#include <span>
#include <string_view>

namespace Superbird::Ai {

// What the AI pane offers to do on a page, as three chips the person can tap. Popular sites get their own, drawn from
// the themes and scripts people share for them (userstyles.org, GitHub userstyles, Greasy Fork); every other web page
// gets the general three, and Superbird's own pages a set about the tabs.
using Suggestions = std::array<std::string_view, 3>;

struct SiteSuggestionEntry {
    std::string_view name; // e.g. "Gmail"
    // Hosts the entry covers. "x.com" is that host, and www.x.com; ".x.com" is x.com and every subdomain.
    std::span<std::string_view const> hosts;
    // A path the page's must start with, such as "/search" for Google Search; empty for any page of the hosts.
    std::string_view path_prefix;
    Suggestions suggestions;
};

std::span<SiteSuggestionEntry const> site_suggestion_entries();

// The general three, for a web page with no entry of its own.
Suggestions const& general_suggestions();

// For Superbird's own pages and every page that is not on the web (the new tab page, about:, files).
Suggestions const& browser_page_suggestions();

// The entry a page's address belongs to: the first whose hosts and path match, or none.
SiteSuggestionEntry const* site_suggestion_entry_for(std::string_view url);

// The chips for a page's address: its site's own, the general ones for any other web page, or the browser page set.
Suggestions const& suggestions_for(std::string_view url);

}
