/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::NewTab {

// How many frequently visited sites the page shows: one row of eight, or two on a wide window.
inline constexpr size_t MAXIMUM_TILES = 16;

// A page from browsing history, with what the history keeps about how often and how lately it was visited.
struct HistoryPage {
    std::string url;
    std::string title;
    double decayed_visit_score { 0 };
    double decayed_direct_score { 0 };
    int64_t score_updated_at_ms { 0 };
    int64_t last_visited_ms { 0 };
    int64_t visit_count { 0 };
    // Where the page's favicon can be found, if it has one (the caller's own handle, passed through).
    std::optional<size_t> favicon_index;
};

struct PinnedSite {
    std::string url;
    std::string title;
};

// A tile on the page: a site the user pinned, or one of the sites visited most.
struct Tile {
    std::string url;
    std::string title;
    std::string site;
    bool pinned { false };
    std::optional<size_t> favicon_index;
};

// The site a web address belongs to, for grouping and hiding: its host in lower case, without "www.". Nothing for an
// address that isn't http(s), or has no host.
std::optional<std::string> site_for_url(std::string_view url);

// A short name for a site, for a tile without a better title: "github.com" for "https://www.github.com/x".
std::string display_name_for_site(std::string_view site);

// What a visit score is worth now, given its half-life. History stores scores as of when they were last updated.
double decayed_score_at(double score, int64_t updated_at_ms, int64_t now_ms, double half_life_days);

// The tiles to show: the pinned sites first, in the order the user put them, then the sites visited most by a
// frecency score (pages typed or picked directly weigh more, and older visits fade), leaving out hidden sites,
// pinned sites and sites that aren't on the web. Each site appears once, as its most visited page.
std::vector<Tile> rank_tiles(std::vector<HistoryPage> const& history, std::vector<PinnedSite> const& pinned,
    std::vector<std::string> const& hidden_sites, int64_t now_ms, size_t limit = MAXIMUM_TILES);

}
