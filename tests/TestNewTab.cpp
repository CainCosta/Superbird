/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/NewTab/NewTabModel.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>

using namespace Superbird::NewTab;

#define EXPECT(cond)                                                                \
    do {                                                                            \
        if (!(cond)) {                                                              \
            std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                           \
        }                                                                           \
    } while (0)

static constexpr int64_t DAY_MS = 86'400'000;
static constexpr int64_t NOW_MS = 1'800'000'000'000;

static HistoryPage page(std::string url, std::string title, double visits, double direct, int64_t days_ago = 0)
{
    return HistoryPage {
        .url = std::move(url),
        .title = std::move(title),
        .decayed_visit_score = visits,
        .decayed_direct_score = direct,
        .score_updated_at_ms = NOW_MS - days_ago * DAY_MS,
        .last_visited_ms = NOW_MS - days_ago * DAY_MS,
        .visit_count = static_cast<int64_t>(visits),
        .favicon_index = {},
    };
}

static void test_site_for_url()
{
    EXPECT(site_for_url("https://www.GitHub.com/caincosta") == "github.com");
    EXPECT(site_for_url("http://news.ycombinator.com:8080/item?id=1") == "news.ycombinator.com");
    EXPECT(site_for_url("https://user:pass@example.com./a") == "example.com");
    EXPECT(site_for_url("https://[::1]:3000/") == "[::1]");
    EXPECT(!site_for_url("about:newtab").has_value());
    EXPECT(!site_for_url("file:///etc/hosts").has_value());
    EXPECT(!site_for_url("https:///nohost").has_value());
}

static void test_decay()
{
    EXPECT(decayed_score_at(8.0, NOW_MS, NOW_MS, 30.0) == 8.0);
    EXPECT(std::abs(decayed_score_at(8.0, NOW_MS - 30 * DAY_MS, NOW_MS, 30.0) - 4.0) < 1e-9);
    // A score from the future counts as now.
    EXPECT(decayed_score_at(8.0, NOW_MS + DAY_MS, NOW_MS, 30.0) == 8.0);
}

static void test_ranks_sites_by_frecency()
{
    std::vector<HistoryPage> history {
        page("https://rarely.example/", "Rarely", 1, 0, 1),
        page("https://github.com/a", "Repo A", 5, 1),
        page("https://github.com/b", "Repo B", 5, 1),
        page("https://typed.example/", "Typed", 2, 6),
        page("https://old.example/", "Old", 20, 0, 365),
    };
    auto tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 4);
    // Typed visits count double, and two pages of one site add up.
    EXPECT(tiles[0].site == "github.com" || tiles[0].site == "typed.example");
    EXPECT(tiles[2].site == "rarely.example");
    // A year-old habit fades below a visit yesterday.
    EXPECT(tiles[3].site == "old.example");
    for (auto const& tile : tiles)
        EXPECT(!tile.pinned);
}

static void test_site_appears_once_as_front_page()
{
    std::vector<HistoryPage> history {
        page("https://github.com/a", "Repo A", 9, 0),
        page("https://www.github.com/", "GitHub", 1, 0),
    };
    auto tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 1);
    EXPECT(tiles[0].url == "https://www.github.com/");
    EXPECT(tiles[0].title == "GitHub");

    // Without a visit to the front page, the tile opens the page visited most and is named after the site.
    tiles = rank_tiles({ page("https://example.com/deep/page", "A very long article title that goes on", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 1);
    EXPECT(tiles[0].url == "https://example.com/deep/page");
    EXPECT(tiles[0].title == "example.com");
}

static void test_picks_the_front_page_visited_most()
{
    // History lists the newest first; an old http://www front page must not win over the one visited today.
    std::vector<HistoryPage> history {
        page("https://example.com/", "Example", 6, 2),
        page("http://www.example.com/", "Example (old)", 1, 0, 365),
    };
    auto tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 1);
    EXPECT(tiles[0].url == "https://example.com/");
}

static void test_pins_come_first_and_hidden_sites_stay_out()
{
    std::vector<HistoryPage> history {
        page("https://a.example/", "A", 9, 0),
        page("https://b.example/", "B", 8, 0),
        page("https://c.example/", "C", 7, 0),
    };
    history[2].favicon_index = 2;
    std::vector<PinnedSite> pinned { { "https://c.example/inbox", "" }, { "https://pinned-only.example/", "Mine" } };
    auto tiles = rank_tiles(history, pinned, { "a.example" }, NOW_MS);
    EXPECT(tiles.size() == 3);
    EXPECT(tiles[0].url == "https://c.example/inbox");
    EXPECT(tiles[0].pinned);
    EXPECT(tiles[0].title == "c.example");
    // A pinned page borrows its site's favicon from history.
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 2 });
    EXPECT(tiles[1].title == "Mine");
    EXPECT(tiles[2].site == "b.example");
}

static void test_limit_and_non_web_pages()
{
    std::vector<HistoryPage> history;
    for (int index = 0; index < 30; ++index)
        history.push_back(page("https://site" + std::to_string(index) + ".example/", "", 1 + index, 0));
    history.push_back(page("about:settings", "Settings", 100, 100));
    history.push_back(page("file:///tmp/x.html", "x", 100, 100));
    auto tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles.size() == MAXIMUM_TILES);
    EXPECT(tiles[0].site == "site29.example");
    EXPECT(rank_tiles(history, {}, {}, NOW_MS, 8).size() == 8);
}

// Characterization tests: they pin how ranking behaves today, edge cases included.

static void test_display_name_is_the_site()
{
    EXPECT(display_name_for_site("github.com") == "github.com");
    EXPECT(display_name_for_site("") == "");
}

static void test_site_for_url_edge_cases()
{
    EXPECT(site_for_url("HTTPS://WWW.Example.COM") == "example.com");
    EXPECT(site_for_url("https://www.") == "www");
    EXPECT(site_for_url("https://www.x/") == "x");
    EXPECT(site_for_url("https://example.com...") == "example.com");
    EXPECT(site_for_url("https://example.com?q=1") == "example.com");
    EXPECT(site_for_url("https://example.com#top") == "example.com");
    EXPECT(site_for_url("https://[::1") == "[::1");
    EXPECT(site_for_url("https://user@:80/") == std::nullopt);
    EXPECT(!site_for_url("ftp://example.com/").has_value());
    EXPECT(!site_for_url("example.com").has_value());
    EXPECT(!site_for_url("").has_value());
}

static void test_pinned_favicon_prefers_exact_page()
{
    std::vector<HistoryPage> history {
        page("https://site.example/other", "Other", 1, 0),
        page("https://site.example/inbox", "Inbox", 1, 0),
        page("https://site.example/third", "Third", 1, 0),
    };
    history[0].favicon_index = 0;
    history[1].favicon_index = 1;
    history[2].favicon_index = 2;
    auto tiles = rank_tiles(history, { { "https://site.example/inbox", "Inbox" } }, {}, NOW_MS);
    EXPECT(tiles.size() == 1);
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 1 });

    // Without an exact match, the first page of the site with a favicon lends it.
    history[1].favicon_index = {};
    tiles = rank_tiles(history, { { "https://site.example/inbox", "Inbox" } }, {}, NOW_MS);
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 0 });

    // An exact match without a favicon doesn't stop the search.
    history[0].favicon_index = {};
    tiles = rank_tiles(history, { { "https://site.example/inbox", "Inbox" } }, {}, NOW_MS);
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 2 });
}

static void test_pins_without_a_site()
{
    // A pin that isn't a web address keeps its url as the title and takes no site.
    std::vector<PinnedSite> pinned { { "about:blank", "" }, { "about:blank", "Again" }, { "https://a.example/x", "A1" }, { "https://a.example/y", "A2" } };
    auto tiles = rank_tiles({ page("https://a.example/", "A", 5, 0) }, pinned, {}, NOW_MS);
    EXPECT(tiles.size() == 3);
    EXPECT(tiles[0].title == "about:blank");
    EXPECT(tiles[0].site.empty());
    EXPECT(!tiles[0].favicon_index.has_value());
    // A second pin of the same address is dropped; a second page of a pinned site is kept.
    EXPECT(tiles[1].url == "https://a.example/x");
    EXPECT(tiles[2].url == "https://a.example/y");
}

static void test_pins_of_hidden_sites_still_show_and_fill_the_limit()
{
    std::vector<PinnedSite> pinned { { "https://hidden.example/", "Hidden" }, { "https://b.example/", "B" }, { "https://c.example/", "C" } };
    auto tiles = rank_tiles({ page("https://d.example/", "D", 5, 0) }, pinned, { "hidden.example" }, NOW_MS, 2);
    EXPECT(tiles.size() == 2);
    EXPECT(tiles[0].site == "hidden.example");
    EXPECT(tiles[1].site == "b.example");
}

static void test_tile_titles_and_scores()
{
    // Equal scores order by site name.
    auto tiles = rank_tiles({ page("https://b.example/", "B", 3, 0), page("https://a.example/", "A", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 2);
    EXPECT(tiles[0].site == "a.example");

    // A front page's title is used up to 24 characters, so 13 accented letters fit.
    tiles = rank_tiles({ page("https://a.example/", "123456789012345678901234", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].title == "123456789012345678901234");
    tiles = rank_tiles({ page("https://a.example/", "1234567890123456789012345", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].title == "a.example");
    tiles = rank_tiles({ page("https://a.example/", "\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9\xC3\xA9", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].title.size() == 26);
    tiles = rank_tiles({ page("https://a.example/", "", 3, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].title == "a.example");

    // A front page can carry a query or a fragment without a slash.
    tiles = rank_tiles({ page("https://a.example/deep", "Deep", 9, 0), page("https://a.example?x=1", "Q", 1, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].url == "https://a.example?x=1");
    tiles = rank_tiles({ page("https://a.example/deep", "Deep", 9, 0), page("https://a.example/?x=1", "Q", 1, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles[0].url == "https://a.example/deep");

    // A tile takes its page's favicon, or else the first one its site has in history.
    std::vector<HistoryPage> history { page("https://a.example/deep", "Deep", 1, 0), page("https://a.example/", "A", 1, 0) };
    history[0].favicon_index = 7;
    tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles[0].url == "https://a.example/");
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 7 });
    history[1].favicon_index = 3;
    tiles = rank_tiles(history, {}, {}, NOW_MS);
    EXPECT(tiles[0].favicon_index == std::optional<size_t> { 3 });

    // A page with no score still shows for its recent visit, until that fades to nothing.
    tiles = rank_tiles({ page("https://zero.example/", "Z", 0, 0, 1) }, {}, {}, NOW_MS);
    EXPECT(tiles.size() == 1);
    tiles = rank_tiles({ page("https://zero.example/", "Z", 0, 0, 100000) }, {}, {}, NOW_MS);
    EXPECT(tiles.empty());
    // A negative score (a broken history row) leaves the site out.
    tiles = rank_tiles({ page("https://neg.example/", "N", -5, 0) }, {}, {}, NOW_MS);
    EXPECT(tiles.empty());
    EXPECT(rank_tiles({}, {}, {}, NOW_MS, 0).empty());
    EXPECT(rank_tiles({ page("https://a.example/", "A", 1, 0) }, { { "https://p.example/", "P" } }, {}, NOW_MS, 0).empty());
}

int main()
{
    test_site_for_url();
    test_decay();
    test_ranks_sites_by_frecency();
    test_site_appears_once_as_front_page();
    test_picks_the_front_page_visited_most();
    test_pins_come_first_and_hidden_sites_stay_out();
    test_limit_and_non_web_pages();
    test_display_name_is_the_site();
    test_site_for_url_edge_cases();
    test_pinned_favicon_prefers_exact_page();
    test_pins_without_a_site();
    test_pins_of_hidden_sites_still_show_and_fill_the_limit();
    test_tile_titles_and_scores();
    std::printf("TestNewTab: all tests passed\n");
    return 0;
}
