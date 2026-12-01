/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/RefPtr.h>
#include <AK/kmalloc.h>
#include <LibDatabase/Database.h>

#include <map>
#include <optional>
#include <string>
#include <vector>

namespace Superbird {

inline constexpr StringView BOOSTS_MODULE_ID = "boosts"sv;

// A style the user (or an AI app on their behalf) saved for a site.
struct Boost {
    std::string pattern;
    std::string css;
    bool enabled { true };
    // Who saved it last: "you", or the name of the AI app.
    std::string author;
    i64 updated_at_ms { 0 };
};

// Sidecar SQLite store (Boosts.db) for the Boosts, one per site pattern, with the last few styles each had so a change can
// be undone. It also sends the enabled styles to every page (WebView::Application::set_site_user_styles), together
// with any style being previewed and not saved yet.
class BoostStore {
    AK_MAKE_NONCOPYABLE(BoostStore);
    AK_MAKE_NONMOVABLE(BoostStore);

public:
    AK_ALLOC_WITH_KMALLOC;

    // How many earlier styles a Boost keeps for undo.
    static constexpr size_t MAXIMUM_VERSIONS = 10;

    static BoostStore& the();

    std::vector<Boost> const& boosts() const { return m_boosts; }
    Boost const* find(std::string const& pattern) const;
    // The Boosts that apply to a host, the broadest first.
    std::vector<Boost const*> boosts_for_host(std::string const& host) const;

    enum class SaveResult : u8 {
        Saved,
        InvalidPattern,
        TooLarge,
        StorageFailed,
    };
    // Creates or replaces the Boost for a pattern (normalized first; the result carries the normalized one). A preview
    // for it ends.
    SaveResult save(std::string const& pattern, std::string const& css, bool enabled, std::string const& author, std::string* normalized_pattern = nullptr);
    bool set_enabled(std::string const& pattern, bool enabled);
    bool remove(std::string const& pattern);
    // Puts back the style a Boost had before its last change. False if there's nothing to go back to.
    bool undo(std::string const& pattern);
    size_t version_count(std::string const& pattern) const;

    // Shows a style on a site's pages without saving it, in place of the saved one, until it's saved or ended.
    bool set_preview(std::string const& pattern, std::string const& css);
    void end_preview(std::string const& pattern);
    void end_all_previews();
    bool has_preview(std::string const& pattern) const { return m_previews.contains(pattern); }

    // Called after any change, so open windows can update what they show.
    u64 add_observer(Function<void()>);
    void remove_observer(u64);

    // Sends the styles to the pages again, e.g. after the module is switched on or off.
    void apply();

private:
    struct Statements {
        Database::StatementID select_boosts { 0 };
        Database::StatementID upsert_boost { 0 };
        Database::StatementID delete_boost { 0 };
        Database::StatementID set_enabled { 0 };
        Database::StatementID insert_version { 0 };
        Database::StatementID select_versions { 0 };
        Database::StatementID delete_latest_version { 0 };
        Database::StatementID trim_versions { 0 };
        Database::StatementID delete_versions { 0 };
    };

    static ErrorOr<NonnullOwnPtr<BoostStore>> create(ByteString const& data_directory);
    static NonnullOwnPtr<BoostStore> create_transient();

    BoostStore() = default;
    BoostStore(NonnullRefPtr<Database::Database>, Statements);

    void load();
    bool write_boost(Boost const&);
    void record_version(Boost const&);
    void forget_latest_version(std::string const& pattern);
    void changed();

    Boost* find_mutable(std::string const& pattern);

    RefPtr<Database::Database> m_database;
    Statements m_statements;
    std::vector<Boost> m_boosts;
    // Each Boost's earlier styles, oldest first, as Boosts.db keeps them.
    std::map<std::string, std::vector<Boost>> m_versions;
    std::map<std::string, std::string> m_previews;
    HashMap<u64, Function<void()>> m_observers;
    u64 m_next_observer_id { 1 };
};

}
