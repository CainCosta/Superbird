/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWeb/Superbird/SiteCustomization.h>

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Superbird::SiteCustomizations {

using Web::Superbird::SiteCustomization::Kind;

// How many earlier versions of a theme or script are kept.
constexpr size_t MAXIMUM_VERSIONS = 20;
constexpr size_t MAXIMUM_SOURCE_BYTES = 2 * 1024 * 1024;
// Who made a change: the person, or an AI app by its name (such as "ai:Claude Code").
constexpr char const* MADE_BY_PERSON = "you";

struct Version {
    int64_t id { 0 };
    std::string source;
    std::string made_by;
    int64_t made_at_ms { 0 };
};

struct Item {
    int64_t id { 0 };
    Kind kind { Kind::Theme };
    std::string source;
    bool enabled { true };
    std::string made_by;
    int64_t created_at_ms { 0 };
    int64_t updated_at_ms { 0 };
    // Earlier sources, newest first.
    std::vector<Version> versions;
    // The libraries a script asked for with @require, as they were when it was installed.
    std::vector<std::pair<std::string, std::string>> libraries;
};

// Which web content processes a list is for. A private window never runs scripts, and runs themes only when the person
// said so.
enum class Audience : uint8_t {
    Normal,
    Private,
};

struct Outcome {
    Outcome(int64_t id_ = 0, std::string error_ = {})
        : id(id_)
        , error(std::move(error_))
    {
    }

    int64_t id { 0 };
    // Why the change was refused, in words for the person. Empty when it went through.
    std::string error;
    // Why a change that went through may not last, such as when it could not be written to disk. Empty otherwise.
    std::string warning;
    bool ok() const { return error.empty(); }
};

// The themes and scripts the person keeps, with their earlier versions. It holds no files or processes, so the same
// rules run in the browser and in the unit tests; the Store keeps it on disk.
class Model {
public:
    std::vector<Item> const& items() const { return m_items; }
    Item const* find(int64_t id) const;
    Item const* find_by_identity(Kind, std::string const& name, std::string const& name_space) const;

    void load(std::vector<Item>);

    // Refuses a file Superbird would not run, or one that is the other kind. A file with the name and namespace of an
    // item that exists replaces its source instead of adding a second item.
    Outcome add_or_replace(Kind, std::string source, std::string made_by, int64_t now_ms);
    Outcome update(int64_t id, std::string source, std::string made_by, int64_t now_ms);
    Outcome restore(int64_t id, int64_t version_id, std::string made_by, int64_t now_ms);
    bool set_enabled(int64_t id, bool enabled);
    bool remove(int64_t id);
    bool set_libraries(int64_t id, std::vector<std::pair<std::string, std::string>>);

    // What the web content process is told: one entry per theme section and per script.
    std::vector<Web::Superbird::SiteCustomization::Entry> entries(Audience, bool themes_in_private_windows) const;
    std::string entries_json(Audience, bool themes_in_private_windows) const;
    // The enabled items that run on an address.
    std::vector<Item const*> active_for(std::string_view url, Audience, bool themes_in_private_windows) const;
    // Every item written for an address, switched on or off, for the toolbar's popup to list and switch.
    std::vector<Item const*> written_for(std::string_view url) const;

private:
    Item* find_mutable(int64_t id);
    void push_version(Item&, std::string made_by, int64_t now_ms);

    std::vector<Item> m_items;
    int64_t m_next_item_id { 1 };
    int64_t m_next_version_id { 1 };
};

}
