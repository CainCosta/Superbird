/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <algorithm>

namespace Superbird::SiteCustomizations {

using namespace Web::Superbird::SiteCustomization;

Item const* Model::find(int64_t id) const
{
    auto it = std::find_if(m_items.begin(), m_items.end(), [&](auto const& item) { return item.id == id; });
    return it == m_items.end() ? nullptr : &*it;
}

Item* Model::find_mutable(int64_t id)
{
    return const_cast<Item*>(find(id));
}

Item const* Model::find_by_identity(Kind kind, std::string const& name, std::string const& name_space) const
{
    for (auto const& item : m_items) {
        if (item.kind != kind)
            continue;
        auto parsed = parse(kind, item.source);
        if (parsed.name == name && parsed.name_space == name_space)
            return &item;
    }
    return nullptr;
}

void Model::load(std::vector<Item> items)
{
    m_items = std::move(items);
    for (auto const& item : m_items) {
        m_next_item_id = std::max(m_next_item_id, item.id + 1);
        for (auto const& version : item.versions)
            m_next_version_id = std::max(m_next_version_id, version.id + 1);
    }
}

// Why a file cannot be kept as this kind, with what it says about itself when it was read. A file too large or of the
// other kind is not read.
static std::pair<std::string, Parsed> check(Kind kind, std::string const& source)
{
    if (source.size() > MAXIMUM_SOURCE_BYTES)
        return { "It is larger than 2 MB.", {} };
    auto found = kind_of_source(source);
    if (found.has_value() && *found != kind)
        return { kind == Kind::Theme ? "This is a user script, not a theme." : "This is a theme, not a user script.", {} };
    auto parsed = parse(kind, source);
    auto error = parsed.error;
    return { std::move(error), std::move(parsed) };
}

void Model::push_version(Item& item, std::string made_by, int64_t now_ms)
{
    item.versions.insert(item.versions.begin(), Version { m_next_version_id++, item.source, std::move(made_by), now_ms });
    if (item.versions.size() > MAXIMUM_VERSIONS)
        item.versions.resize(MAXIMUM_VERSIONS);
}

Outcome Model::add_or_replace(Kind kind, std::string source, std::string made_by, int64_t now_ms)
{
    auto [error, parsed] = check(kind, source);
    if (!error.empty())
        return { 0, error };
    if (auto const* existing = find_by_identity(kind, parsed.name, parsed.name_space))
        return update(existing->id, std::move(source), std::move(made_by), now_ms);

    Item item;
    item.id = m_next_item_id++;
    item.kind = kind;
    item.source = std::move(source);
    item.made_by = std::move(made_by);
    item.created_at_ms = now_ms;
    item.updated_at_ms = now_ms;
    auto id = item.id;
    m_items.push_back(std::move(item));
    return { id, {} };
}

Outcome Model::update(int64_t id, std::string source, std::string made_by, int64_t now_ms)
{
    auto* item = find_mutable(id);
    if (!item)
        return { 0, "That item is gone." };
    if (auto error = check(item->kind, source).first; !error.empty())
        return { id, error };
    if (item->source == source)
        return { id, {} };
    push_version(*item, item->made_by, item->updated_at_ms);
    item->source = std::move(source);
    item->made_by = std::move(made_by);
    item->updated_at_ms = now_ms;
    return { id, {} };
}

Outcome Model::restore(int64_t id, int64_t version_id, std::string made_by, int64_t now_ms)
{
    auto* item = find_mutable(id);
    if (!item)
        return { 0, "That item is gone." };
    auto version = std::find_if(item->versions.begin(), item->versions.end(), [&](auto const& candidate) { return candidate.id == version_id; });
    if (version == item->versions.end())
        return { id, "That version is no longer kept." };
    return update(id, version->source, std::move(made_by), now_ms);
}

bool Model::set_enabled(int64_t id, bool enabled)
{
    auto* item = find_mutable(id);
    if (!item)
        return false;
    item->enabled = enabled;
    return true;
}

bool Model::remove(int64_t id)
{
    auto it = std::find_if(m_items.begin(), m_items.end(), [&](auto const& item) { return item.id == id; });
    if (it == m_items.end())
        return false;
    m_items.erase(it);
    return true;
}

bool Model::set_libraries(int64_t id, std::vector<std::pair<std::string, std::string>> libraries)
{
    auto* item = find_mutable(id);
    if (!item)
        return false;
    item->libraries = std::move(libraries);
    return true;
}

static bool runs_for(Item const& item, Audience audience, bool themes_in_private_windows)
{
    if (!item.enabled)
        return false;
    if (audience == Audience::Private)
        return item.kind == Kind::Theme && themes_in_private_windows;
    return true;
}

std::vector<Entry> Model::entries(Audience audience, bool themes_in_private_windows) const
{
    std::vector<Entry> result;
    for (auto const& item : m_items) {
        if (!runs_for(item, audience, themes_in_private_windows))
            continue;
        auto parsed = parse(item.kind, item.source);
        if (!parsed.error.empty())
            continue;
        if (item.kind == Kind::Theme) {
            for (auto const& section : parsed.sections)
                result.push_back({ .id = item.id, .kind = Kind::Theme, .includes = section.patterns, .excludes = {}, .no_frames = false, .content = force_important(section.css) });
        } else {
            std::vector<std::string> libraries;
            for (auto const& url : parsed.requires_) {
                for (auto const& [library_url, body] : item.libraries) {
                    if (library_url == url)
                        libraries.push_back(body);
                }
            }
            result.push_back({ .id = item.id, .kind = Kind::Script, .includes = parsed.includes, .excludes = parsed.excludes, .no_frames = parsed.no_frames, .content = compose_script(parsed, libraries) });
        }
    }
    return result;
}

std::string Model::entries_json(Audience audience, bool themes_in_private_windows) const
{
    return entries_to_json(entries(audience, themes_in_private_windows));
}

std::vector<Item const*> Model::active_for(std::string_view url, Audience audience, bool themes_in_private_windows) const
{
    std::vector<Item const*> result;
    for (auto const& item : m_items) {
        if (!runs_for(item, audience, themes_in_private_windows))
            continue;
        auto parsed = parse(item.kind, item.source);
        if (!parsed.error.empty())
            continue;
        if (applies(parsed, url))
            result.push_back(&item);
    }
    return result;
}

std::vector<Item const*> Model::written_for(std::string_view url) const
{
    std::vector<Item const*> result;
    for (auto const& item : m_items) {
        auto parsed = parse(item.kind, item.source);
        if (parsed.error.empty() && applies(parsed, url))
            result.push_back(&item);
    }
    return result;
}

}
