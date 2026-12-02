/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/ByteString.h>
#include <AK/Error.h>
#include <AK/Function.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/RefPtr.h>
#include <AK/kmalloc.h>
#include <LibDatabase/Database.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <utility>
#include <vector>

namespace Superbird::SiteCustomizations {

// Sidecar SQLite store (SiteCustomizations.db) for the themes and scripts the person keeps, their earlier versions, and
// the libraries their scripts asked for. Every change goes to the Model's rules first and is written whole, so what is
// on disk is always what the Model holds.
class Store {
    AK_MAKE_NONCOPYABLE(Store);
    AK_MAKE_NONMOVABLE(Store);

public:
    AK_ALLOC_WITH_KMALLOC;

    // The app's persistent store, or a transient one if this run keeps no data or the file can't be opened.
    static Store& the();

    Model const& model() const { return m_model; }

    Outcome install(Kind, std::string source, std::string made_by);
    Outcome update(int64_t id, std::string source, std::string made_by);
    Outcome restore(int64_t id, int64_t version_id, std::string made_by);
    void set_enabled(int64_t id, bool enabled);
    // Words to tell the person when the item is gone only until they quit; empty when it's gone for good.
    std::string remove(int64_t id);
    Outcome set_libraries(int64_t id, std::vector<std::pair<std::string, std::string>>);

    // Runs after every change, whoever made it.
    size_t add_observer(Function<void()>);
    void remove_observer(size_t id);

private:
    struct Statements {
        Database::StatementID select_items { 0 };
        Database::StatementID select_versions { 0 };
        Database::StatementID select_libraries { 0 };
        Database::StatementID replace_item { 0 };
        Database::StatementID delete_item { 0 };
        Database::StatementID delete_versions { 0 };
        Database::StatementID insert_version { 0 };
        Database::StatementID delete_libraries { 0 };
        Database::StatementID insert_library { 0 };
    };

    static ErrorOr<NonnullOwnPtr<Store>> create(ByteString const& data_directory);
    static NonnullOwnPtr<Store> create_transient();

    Store() = default;
    Store(NonnullRefPtr<Database::Database>, Statements);

    void load();
    // Why the item could not be written to disk, or nothing when it was.
    // `whole` also writes the item's earlier versions and libraries; a switch on or off changes only the item's own row.
    enum class Whole { Yes, No };
    Optional<std::string> persist(int64_t id, Whole = Whole::Yes);
    // Adds why a change could not be written to its outcome, so the person is not told it was saved.
    Outcome persisted(Outcome);
    std::string forget(int64_t id);
    void notify();

    RefPtr<Database::Database> m_database;
    // NB: Off when the file could not be read: writing then could reuse the ids of the rows it holds and overwrite them.
    bool m_can_write { true };
    Statements m_statements;
    Model m_model;
    Vector<std::pair<size_t, Function<void()>>> m_observers;
    size_t m_next_observer_id { 1 };
};

}
