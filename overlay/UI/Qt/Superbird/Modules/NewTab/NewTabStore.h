/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/RefPtr.h>
#include <AK/kmalloc.h>
#include <LibDatabase/Database.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabModel.h>

#include <string>
#include <vector>

namespace Superbird {

// Sidecar SQLite store (NewTab.db) for what the user changed on the New Tab page: the sites they pinned, in their order,
// and the sites they took off it.
class NewTabStore {
public:
    // What a pin may hold. Longer addresses aren't pinned, and longer titles aren't kept.
    static constexpr size_t MAXIMUM_URL_BYTES = 8192;
    static constexpr size_t MAXIMUM_TITLE_BYTES = 1024;

private:
    AK_MAKE_NONCOPYABLE(NewTabStore);
    AK_MAKE_NONMOVABLE(NewTabStore);

public:
    AK_ALLOC_WITH_KMALLOC;

    // The app's persistent store, or a transient one if this run keeps no data or the file can't be opened.
    static NewTabStore& the();

    std::vector<NewTab::PinnedSite> const& pinned_sites() const { return m_pinned; }
    std::vector<std::string> const& hidden_sites() const { return m_hidden; }

    void set_pinned_sites(std::vector<NewTab::PinnedSite>);
    void hide_site(std::string const& site);
    void show_all_sites();

private:
    struct Statements {
        Database::StatementID select_pins { 0 };
        Database::StatementID delete_pins { 0 };
        Database::StatementID insert_pin { 0 };
        Database::StatementID select_hidden { 0 };
        Database::StatementID insert_hidden { 0 };
        Database::StatementID delete_hidden { 0 };
    };

    static ErrorOr<NonnullOwnPtr<NewTabStore>> create(ByteString const& data_directory);
    static NonnullOwnPtr<NewTabStore> create_transient();

    NewTabStore() = default;
    NewTabStore(NonnullRefPtr<Database::Database>, Statements);

    void load();

    RefPtr<Database::Database> m_database;
    Statements m_statements;
    std::vector<NewTab::PinnedSite> m_pinned;
    std::vector<std::string> m_hidden;
};

}
