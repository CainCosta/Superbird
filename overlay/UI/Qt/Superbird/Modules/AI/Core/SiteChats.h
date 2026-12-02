/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace Superbird::Ai {

// The AI pane keeps one conversation per site: every tab of outlook.com shares one, nytimes.com has its own. A site is
// a registrable domain (outlook.com for outlook.live.com); pages with none (about:, file:) share BROWSER_SITE.
inline constexpr std::string_view BROWSER_SITE = "superbird";

// A conversation left alone this long starts fresh with the next message; the site's notes stay.
inline constexpr int64_t SITE_CHAT_IDLE_SECONDS = 7 * 24 * 60 * 60;

// The name the pane shows for a site: its first part, capitalized ("outlook.com" is "Outlook"), or "Superbird" for
// the browser's own pages.
std::string site_label(std::string_view site);

// The notes file of a site, relative to the AI folder: sites/<site>.md. Empty for a site whose name could lead out of
// the folder.
std::string site_notes_path(std::string_view site);

// What Superbird tells the agent about a site's conversation, added to the agent's own instructions: which site it is
// for, and the notes to read first and keep up to date.
std::string site_instructions(std::string_view site);

// What goes before a message sent from another site than the conversation's own, while the conversation follows the
// person; empty when the message comes from its own site.
std::string site_context(std::string_view home_site, std::string_view current_site);

struct SiteChat {
    std::string session_id;
    // When the person last wrote in it, in seconds since 1970.
    int64_t last_used { 0 };
};

// Which agent conversation belongs to which site, per agent, kept in a file in the AI folder so the conversations go on
// after a restart. The file is Superbird's; one it cannot read is taken as empty.
class SiteChats {
public:
    explicit SiteChats(std::string path);

    // The conversation to go on with on a site, unless it was left alone too long by `now`.
    std::optional<SiteChat> find(std::string_view agent, std::string_view site, int64_t now) const;
    void remember(std::string_view agent, std::string_view site, SiteChat);
    // Marks the conversation as used now.
    void touch(std::string_view agent, std::string_view site, int64_t now);
    void forget(std::string_view agent, std::string_view site);
    // Forgets the site's conversation only while it is still `session_id`; false when another one took its place.
    bool forget_if(std::string_view agent, std::string_view site, std::string_view session_id);

    // Writes the file; false when it cannot be written.
    bool save() const;

private:
    void load();

    std::string m_path;
    std::map<std::string, std::map<std::string, SiteChat>, std::less<>> m_chats;
};

}
