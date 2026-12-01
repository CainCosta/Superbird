/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/NewTab/NewTabModel.h>

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

namespace Superbird::NewTab {

static constexpr size_t MAXIMUM_TITLE_LENGTH = 24;

static std::string to_lower(std::string_view text)
{
    std::string lowered(text);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return lowered;
}

std::optional<std::string> site_for_url(std::string_view url)
{
    auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos)
        return {};
    auto scheme = to_lower(url.substr(0, scheme_end));
    if (scheme != "http" && scheme != "https")
        return {};

    auto rest = url.substr(scheme_end + 3);
    auto host_end = rest.find_first_of("/?#");
    auto authority = rest.substr(0, host_end);
    // Drop credentials and the port.
    if (auto at = authority.rfind('@'); at != std::string_view::npos)
        authority = authority.substr(at + 1);
    if (!authority.empty() && authority.front() == '[') {
        auto close = authority.find(']');
        authority = close == std::string_view::npos ? authority : authority.substr(0, close + 1);
    } else if (auto colon = authority.find(':'); colon != std::string_view::npos) {
        authority = authority.substr(0, colon);
    }
    while (!authority.empty() && authority.back() == '.')
        authority.remove_suffix(1);
    if (authority.empty())
        return {};

    auto host = to_lower(authority);
    if (host.starts_with("www.") && host.size() > 4)
        host = host.substr(4);
    return host;
}

std::string display_name_for_site(std::string_view site)
{
    return std::string(site);
}

double decayed_score_at(double score, int64_t updated_at_ms, int64_t now_ms, double half_life_days)
{
    auto age_in_days = std::max(0.0, static_cast<double>(now_ms - updated_at_ms) / 86'400'000.0);
    return score * std::pow(0.5, age_in_days / half_life_days);
}

// The same weights the location bar's ranking uses: a visit fades with a 30-day half-life, a page the user typed or
// picked directly with a 60-day one, and the most recent visit adds a little for two weeks.
static double frecency(HistoryPage const& page, int64_t now_ms)
{
    auto visit_score = decayed_score_at(page.decayed_visit_score, page.score_updated_at_ms, now_ms, 30.0);
    auto direct_score = decayed_score_at(page.decayed_direct_score, page.score_updated_at_ms, now_ms, 60.0);
    auto age_in_days = std::max(0.0, static_cast<double>(now_ms - page.last_visited_ms) / 86'400'000.0);
    auto recent = std::pow(0.5, age_in_days / 14.0);
    return 2.0 * direct_score + visit_score + 0.5 * recent;
}

std::vector<Tile> rank_tiles(std::vector<HistoryPage> const& history, std::vector<PinnedSite> const& pinned,
    std::vector<std::string> const& hidden_sites, int64_t now_ms, size_t limit)
{
    std::vector<Tile> tiles;
    std::set<std::string> taken_sites(hidden_sites.begin(), hidden_sites.end());
    std::set<std::string> taken_urls;

    for (auto const& pin : pinned) {
        if (tiles.size() >= limit)
            return tiles;
        if (taken_urls.contains(pin.url))
            continue;
        auto site = site_for_url(pin.url).value_or(std::string {});
        Tile tile { .url = pin.url, .title = pin.title, .site = site, .pinned = true, .favicon_index = {} };
        // A pinned page shows the favicon history has for it, or for its site.
        for (auto const& page : history) {
            if (page.url == pin.url && page.favicon_index.has_value()) {
                tile.favicon_index = page.favicon_index;
                break;
            }
            if (!tile.favicon_index.has_value() && !site.empty() && page.favicon_index.has_value() && site_for_url(page.url) == site)
                tile.favicon_index = page.favicon_index;
        }
        if (tile.title.empty())
            tile.title = display_name_for_site(site.empty() ? std::string_view { pin.url } : std::string_view { site });
        taken_urls.insert(pin.url);
        if (!site.empty())
            taken_sites.insert(site);
        tiles.push_back(std::move(tile));
    }

    struct SiteScore {
        double score { 0 };
        double best_page_score { -1 };
        HistoryPage const* best_page { nullptr };
        HistoryPage const* root_page { nullptr };
        double root_page_score { -1 };
        std::optional<size_t> favicon_index;
    };
    std::map<std::string, SiteScore> sites;
    for (auto const& page : history) {
        auto site = site_for_url(page.url);
        if (!site.has_value() || taken_sites.contains(*site))
            continue;
        auto score = frecency(page, now_ms);
        auto& entry = sites[*site];
        entry.score += score;
        if (score > entry.best_page_score) {
            entry.best_page_score = score;
            entry.best_page = &page;
        }
        if (!entry.favicon_index.has_value())
            entry.favicon_index = page.favicon_index;
        // The site's front page, when it was visited, is what the tile opens.
        auto path_start = page.url.find("://");
        auto rest = std::string_view(page.url).substr(path_start + 3);
        auto slash = rest.find('/');
        // NB: Of several front pages (http and https, with and without www), the one visited most wins.
        if ((slash == std::string_view::npos || rest.substr(slash) == "/") && score > entry.root_page_score) {
            entry.root_page = &page;
            entry.root_page_score = score;
        }
    }

    std::vector<std::pair<std::string, SiteScore>> ranked(sites.begin(), sites.end());
    std::stable_sort(ranked.begin(), ranked.end(), [](auto const& left, auto const& right) {
        if (left.second.score != right.second.score)
            return left.second.score > right.second.score;
        return left.first < right.first;
    });

    for (auto const& [site, score] : ranked) {
        if (tiles.size() >= limit)
            break;
        auto const* page = score.root_page ? score.root_page : score.best_page;
        if (!page || score.score <= 0)
            continue;
        Tile tile {
            .url = page->url,
            .title = page->title,
            .site = site,
            .pinned = false,
            .favicon_index = page->favicon_index.has_value() ? page->favicon_index : score.favicon_index,
        };
        // A front page's own short title reads well ("GitHub"); otherwise the site's name does.
        if (page != score.root_page || tile.title.empty() || tile.title.size() > MAXIMUM_TITLE_LENGTH)
            tile.title = display_name_for_site(site);
        tiles.push_back(std::move(tile));
    }
    return tiles;
}

}
