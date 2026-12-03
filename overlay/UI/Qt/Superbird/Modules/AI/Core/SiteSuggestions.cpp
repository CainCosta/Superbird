/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/SiteSuggestions.h>

#include <string>

namespace Superbird::Ai {

namespace {

// NB: Every chip is something the pane can make: a theme (CSS), a user script, or an answer from the page's text. The
//     order is the order of what people share most for the site.
// NB: A chip about colors matches the browser (browser_theme), the one look of the person's the AI can read.
// NB: More specific entries come first: mail.google.com and docs.google.com before Google Search.

constexpr std::string_view GMAIL[] = { "mail.google.com" };
constexpr std::string_view GOOGLE_DOCS[] = { "docs.google.com" };
constexpr std::string_view GOOGLE_SEARCH[] = { "google.com" };
constexpr std::string_view FACEBOOK[] = { "facebook.com", "m.facebook.com", "web.facebook.com" };
constexpr std::string_view YOUTUBE[] = { "youtube.com", "m.youtube.com" };
constexpr std::string_view WIKIPEDIA[] = { ".wikipedia.org" };
constexpr std::string_view DISCORD[] = { "discord.com", "ptb.discord.com", "canary.discord.com" };
constexpr std::string_view X[] = { "x.com", "twitter.com", "mobile.twitter.com" };
constexpr std::string_view GITHUB[] = { "github.com" };
constexpr std::string_view REDDIT[] = { ".reddit.com" };
constexpr std::string_view TWITCH[] = { ".twitch.tv" };
constexpr std::string_view WHATSAPP[] = { "web.whatsapp.com" };
constexpr std::string_view INSTAGRAM[] = { "instagram.com" };
constexpr std::string_view CHATGPT[] = { "chatgpt.com", "chat.openai.com" };
constexpr std::string_view AMAZON[] = { "amazon.com", "smile.amazon.com", "amazon.ca", "amazon.com.mx", "amazon.com.br", "amazon.co.uk", "amazon.de", "amazon.fr", "amazon.it", "amazon.es", "amazon.nl", "amazon.co.jp", "amazon.in", "amazon.com.au" };
constexpr std::string_view LINKEDIN[] = { "linkedin.com" };
constexpr std::string_view ROBLOX[] = { ".roblox.com" };
constexpr std::string_view TUMBLR[] = { "tumblr.com" };

constexpr SiteSuggestionEntry ENTRIES[] = {
    { "Gmail", GMAIL, {}, { "Hide the side panels and promos", "Make Gmail dark", "Make the inbox denser" } },
    { "Google Docs", GOOGLE_DOCS, {}, { "Make the editor dark", "Widen the page", "Summarize this doc" } },
    { "Google Search", GOOGLE_SEARCH, "/search", { "Hide AI Overviews and sponsored results", "Move the search tools to a sidebar", "Make search dark" } },
    { "Facebook", FACEBOOK, {}, { "Hide Reels and suggested posts", "Widen the feed", "Restyle Facebook to match the browser" } },
    { "YouTube", YOUTUBE, {}, { "Hide Shorts and recommendations", "Make YouTube dark", "Customize the logo and progress bar" } },
    { "Wikipedia", WIKIPEDIA, {}, { "Make Wikipedia dark", "Give it a clean reading layout", "Summarize this article" } },
    { "Discord", DISCORD, {}, { "Restyle Discord to match the browser", "Use a compact layout", "Hide the Nitro upsells" } },
    { "X", X, {}, { "Hide spam, trends and who to follow", "Bring back the old Twitter look", "Make X dark to match the browser" } },
    { "GitHub", GITHUB, {}, { "Make GitHub dark to match the browser", "Wrap long code lines", "Widen the layout" } },
    { "Reddit", REDDIT, {}, { "Hide promoted posts and clutter", "Stop the login popups", "Switch to old Reddit" } },
    { "Twitch", TWITCH, {}, { "Calm down the chat and sidebar", "Restyle Twitch to match the browser", "Hide recommended channels" } },
    { "WhatsApp", WHATSAPP, {}, { "Restyle WhatsApp to match the browser", "Use a compact chat layout", "Blur messages until I hover" } },
    { "Instagram", INSTAGRAM, {}, { "Hide Reels and suggested posts", "Show bigger photos in two columns", "Widen the DMs" } },
    { "ChatGPT", CHATGPT, {}, { "Widen the chat column", "Make it denser and calmer", "Restyle ChatGPT to match the browser" } },
    { "Amazon", AMAZON, {}, { "Hide sponsored products", "Show who is really selling this", "Summarize the reviews" } },
    { "LinkedIn", LINKEDIN, {}, { "Hide promoted and suggested posts", "Hide the feed, keep messages and jobs", "Summarize this profile" } },
    { "Roblox", ROBLOX, {}, { "Give Roblox a custom background", "Recolor the buttons", "Make Roblox dark" } },
    { "Tumblr", TUMBLR, {}, { "Retheme my dashboard", "Hide the sidebar and ads", "Make Tumblr dark" } },
};

constexpr Suggestions GENERAL { "Make this site dark", "Hide the clutter on this page", "Restyle to match the browser" };
constexpr Suggestions BROWSER_PAGE { "Summarize my open tabs", "Close my duplicate tabs", "What can you do?" };

char lower(char c)
{
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
}

struct Address {
    std::string host;
    std::string path;
};

// The host and path of an http or https address, or nothing for any other.
bool parse(std::string_view url, Address& address)
{
    auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos)
        return false;
    std::string scheme;
    for (auto c : url.substr(0, scheme_end))
        scheme += lower(c);
    if (scheme != "http" && scheme != "https")
        return false;
    auto rest = url.substr(scheme_end + 3);
    auto authority_end = rest.find_first_of("/?#");
    auto authority = rest.substr(0, authority_end);
    if (auto at = authority.rfind('@'); at != std::string_view::npos)
        authority = authority.substr(at + 1);
    // NB: An IPv6 address keeps its colons; no site entry names one, so it only needs to not be cut short.
    if (!authority.empty() && authority.front() == '[') {
        if (auto close = authority.find(']'); close != std::string_view::npos)
            authority = authority.substr(0, close + 1);
    } else if (auto colon = authority.find(':'); colon != std::string_view::npos) {
        authority = authority.substr(0, colon);
    }
    address.host.clear();
    for (auto c : authority)
        address.host += lower(c);
    while (!address.host.empty() && address.host.back() == '.')
        address.host.pop_back();
    if (address.host.empty())
        return false;
    address.path = "/";
    if (authority_end != std::string_view::npos && rest[authority_end] == '/') {
        auto path = rest.substr(authority_end);
        address.path = std::string(path.substr(0, path.find_first_of("?#")));
    }
    return true;
}

bool host_matches(std::string_view host, std::string_view pattern)
{
    if (!pattern.empty() && pattern.front() == '.') {
        auto domain = pattern.substr(1);
        if (host == domain)
            return true;
        return host.size() > pattern.size() && host.substr(host.size() - pattern.size()) == pattern;
    }
    if (host == pattern)
        return true;
    return host.size() == pattern.size() + 4 && host.starts_with("www.") && host.substr(4) == pattern;
}

bool path_matches(std::string_view path, std::string_view prefix)
{
    if (prefix.empty() || path == prefix)
        return true;
    return path.size() > prefix.size() && path.starts_with(prefix) && path[prefix.size()] == '/';
}

}

std::span<SiteSuggestionEntry const> site_suggestion_entries()
{
    return ENTRIES;
}

Suggestions const& general_suggestions()
{
    return GENERAL;
}

Suggestions const& browser_page_suggestions()
{
    return BROWSER_PAGE;
}

SiteSuggestionEntry const* site_suggestion_entry_for(std::string_view url)
{
    Address address;
    if (!parse(url, address))
        return nullptr;
    for (auto const& entry : ENTRIES) {
        if (!path_matches(address.path, entry.path_prefix))
            continue;
        for (auto host : entry.hosts) {
            if (host_matches(address.host, host))
                return &entry;
        }
    }
    return nullptr;
}

Suggestions const& suggestions_for(std::string_view url)
{
    if (auto const* entry = site_suggestion_entry_for(url))
        return entry->suggestions;
    Address address;
    return parse(url, address) ? GENERAL : BROWSER_PAGE;
}

}
