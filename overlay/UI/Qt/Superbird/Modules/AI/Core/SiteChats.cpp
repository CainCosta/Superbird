/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteChats.h>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <system_error>

namespace Superbird::Ai {

// NB: Bigger than any file of this kind; a larger one is not Superbird's and is not read.
static constexpr std::streamsize MAX_FILE_BYTES = 4 * 1024 * 1024;

static bool is_site_name(std::string_view site)
{
    if (site.empty() || site.size() > 253 || site.front() == '.' || site.find("..") != std::string_view::npos)
        return false;
    for (char c : site) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '-'))
            return false;
    }
    return true;
}

std::string site_label(std::string_view site)
{
    if (site.empty() || site == BROWSER_SITE)
        return "Superbird";
    auto first = std::string(site.substr(0, site.find('.')));
    if (first.empty())
        return std::string(site);
    if (first[0] >= 'a' && first[0] <= 'z')
        first[0] = static_cast<char>(first[0] - 'a' + 'A');
    return first;
}

std::string site_notes_path(std::string_view site)
{
    if (!is_site_name(site))
        return {};
    return "sites/" + std::string(site) + ".md";
}

std::string site_instructions(std::string_view site)
{
    if (site == BROWSER_SITE) {
        return "This conversation is the one Superbird keeps for its own pages (the new tab page, settings, local files). "
               "Each website has a conversation of its own.";
    }
    auto notes = site_notes_path(site);
    std::string text = "This conversation belongs to the website " + std::string(site)
        + " in Superbird: the person opens it from any tab of that site, and each other site has a conversation of its own.";
    if (!notes.empty()) {
        text += " Your notes on this site are in " + notes
            + " in your working folder. Read them before you answer the first message. When the person tells you something "
              "lasting about how they use this site (an account they use, a preference, a theme or script that is theirs), "
              "add it there as a short line, and fix lines that turn out wrong. Keep the file short; it outlasts this "
              "conversation.";
    }
    text += " A message may start with a <superbird-context> block from Superbird saying the person is on another site; "
            "then the current tab is that site, and the conversation still belongs to "
        + std::string(site) + ".";
    return text;
}

std::string site_context(std::string_view home_site, std::string_view current_site)
{
    if (current_site.empty() || current_site == home_site)
        return {};
    return "The person brought this conversation along to "
        + std::string(current_site == BROWSER_SITE ? std::string_view("one of Superbird's own pages") : current_site)
        + "; their current tab is there now.";
}

SiteChats::SiteChats(std::string path)
    : m_path(std::move(path))
{
    load();
}

void SiteChats::load()
{
    std::ifstream file(m_path, std::ios::binary);
    if (!file)
        return;
    std::string text(static_cast<size_t>(MAX_FILE_BYTES) + 1, '\0');
    file.read(text.data(), MAX_FILE_BYTES + 1);
    if (file.gcount() > MAX_FILE_BYTES)
        return;
    text.resize(static_cast<size_t>(file.gcount()));
    auto json = Json::parse(text);
    if (!json || !json->is_object())
        return;
    auto const* agents = json->find("agents");
    if (!agents || !agents->is_object())
        return;
    for (auto const& [agent, sites] : agents->members()) {
        if (!sites.is_object())
            continue;
        for (auto const& [site, chat] : sites.members()) {
            auto session_id = chat.string_at("session");
            if (!session_id || session_id->empty() || !is_site_name(site))
                continue;
            m_chats[agent][site] = { *session_id, chat.integer_at("lastUsed").value_or(0) };
        }
    }
}

std::optional<SiteChat> SiteChats::find(std::string_view agent, std::string_view site, int64_t now) const
{
    auto sites = m_chats.find(agent);
    if (sites == m_chats.end())
        return std::nullopt;
    auto chat = sites->second.find(std::string(site));
    if (chat == sites->second.end())
        return std::nullopt;
    if (now - chat->second.last_used > SITE_CHAT_IDLE_SECONDS)
        return std::nullopt;
    return chat->second;
}

void SiteChats::remember(std::string_view agent, std::string_view site, SiteChat chat)
{
    if (!is_site_name(site) || chat.session_id.empty())
        return;
    m_chats[std::string(agent)][std::string(site)] = std::move(chat);
}

void SiteChats::touch(std::string_view agent, std::string_view site, int64_t now)
{
    auto sites = m_chats.find(agent);
    if (sites == m_chats.end())
        return;
    if (auto chat = sites->second.find(std::string(site)); chat != sites->second.end())
        chat->second.last_used = now;
}

void SiteChats::forget(std::string_view agent, std::string_view site)
{
    auto sites = m_chats.find(agent);
    if (sites != m_chats.end())
        sites->second.erase(std::string(site));
}

bool SiteChats::forget_if(std::string_view agent, std::string_view site, std::string_view session_id)
{
    auto sites = m_chats.find(agent);
    if (sites == m_chats.end())
        return false;
    auto chat = sites->second.find(std::string(site));
    if (chat == sites->second.end() || chat->second.session_id != session_id)
        return false;
    sites->second.erase(chat);
    return true;
}

bool SiteChats::save() const
{
    auto agents = Json::object();
    for (auto const& [agent, sites] : m_chats) {
        auto entries = Json::object();
        for (auto const& [site, chat] : sites) {
            auto entry = Json::object();
            entry.set("session", Json::string(chat.session_id));
            entry.set("lastUsed", Json::integer(chat.last_used));
            entries.set(site, std::move(entry));
        }
        agents.set(agent, std::move(entries));
    }
    auto root = Json::object();
    root.set("version", Json::integer(1));
    root.set("agents", std::move(agents));
    // NB: Written beside it and moved over it, so a crash leaves the old file rather than half a new one.
    std::error_code error;
    auto path = std::filesystem::path(m_path);
    std::filesystem::create_directories(path.parent_path(), error);
    auto temporary = path;
    temporary += ".new";
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (!file)
            return false;
        file << root.serialize();
        if (!file)
            return false;
    }
    std::filesystem::rename(temporary, path, error);
    return !error;
}

}
