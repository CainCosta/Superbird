/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/Format.h>
#include <AK/OwnPtr.h>
#include <AK/Time.h>
#include <LibDatabase/ResultRow.h>
#include <UI/Qt/Superbird/Core/StdString.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>

namespace Superbird::SiteCustomizations {

static constexpr auto STORE_NAME = "SiteCustomizations"sv;
static constexpr size_t MAXIMUM_TEXT_BYTES = MAXIMUM_SOURCE_BYTES + 1024;
static constexpr size_t MAXIMUM_SHORT_TEXT_BYTES = 1024;

static String to_ak_string(std::string const& text)
{
    return String::from_utf8_with_replacement_character(StringView { text.data(), text.size() });
}

static int64_t now_ms()
{
    return UnixDateTime::now().milliseconds_since_epoch();
}

Store::Store(NonnullRefPtr<Database::Database> database, Statements statements)
    : m_database(move(database))
    , m_statements(statements)
{
}

NonnullOwnPtr<Store> Store::create_transient()
{
    return adopt_own(*new Store());
}

ErrorOr<NonnullOwnPtr<Store>> Store::create(ByteString const& data_directory)
{
    auto database = TRY(Database::Database::create(data_directory, STORE_NAME));
    TRY(database->set_busy_timeout(2000));

    auto migrations = to_array<Database::Migration>({
        {
            .version = 1,
            .sql = R"#(
                CREATE TABLE IF NOT EXISTS Items (
                    id INTEGER PRIMARY KEY,
                    kind TEXT NOT NULL,
                    source TEXT NOT NULL,
                    enabled INTEGER NOT NULL,
                    made_by TEXT NOT NULL,
                    created_at INTEGER NOT NULL,
                    updated_at INTEGER NOT NULL
                );
                CREATE TABLE IF NOT EXISTS Versions (
                    id INTEGER PRIMARY KEY,
                    item_id INTEGER NOT NULL,
                    source TEXT NOT NULL,
                    made_by TEXT NOT NULL,
                    made_at INTEGER NOT NULL
                );
                CREATE INDEX IF NOT EXISTS VersionsByItem ON Versions (item_id);
                CREATE TABLE IF NOT EXISTS Libraries (
                    item_id INTEGER NOT NULL,
                    position INTEGER NOT NULL,
                    url TEXT NOT NULL,
                    body TEXT NOT NULL,
                    PRIMARY KEY (item_id, position)
                );
            )#",
            .backfill = {},
        },
    });
    if (TRY(database->migrate(STORE_NAME, migrations)) != Database::MigrationOutcome::Success)
        return Error::from_string_literal("The themes and scripts were saved by a newer Superbird version");

    Statements statements {};
    statements.select_items = TRY(database->prepare_statement("SELECT id, kind, source, enabled, made_by, created_at, updated_at FROM Items ORDER BY id;"sv));
    statements.select_versions = TRY(database->prepare_statement("SELECT id, item_id, source, made_by, made_at FROM Versions ORDER BY item_id, id DESC;"sv));
    statements.select_libraries = TRY(database->prepare_statement("SELECT item_id, url, body FROM Libraries ORDER BY item_id, position;"sv));
    statements.replace_item = TRY(database->prepare_statement("INSERT OR REPLACE INTO Items (id, kind, source, enabled, made_by, created_at, updated_at) VALUES (:id, :kind, :source, :enabled, :made_by, :created_at, :updated_at);"sv));
    statements.delete_item = TRY(database->prepare_statement("DELETE FROM Items WHERE id = :id;"sv));
    statements.delete_versions = TRY(database->prepare_statement("DELETE FROM Versions WHERE item_id = :id;"sv));
    statements.insert_version = TRY(database->prepare_statement("INSERT INTO Versions (id, item_id, source, made_by, made_at) VALUES (:id, :item_id, :source, :made_by, :made_at);"sv));
    statements.delete_libraries = TRY(database->prepare_statement("DELETE FROM Libraries WHERE item_id = :id;"sv));
    statements.insert_library = TRY(database->prepare_statement("INSERT INTO Libraries (item_id, position, url, body) VALUES (:item_id, :position, :url, :body);"sv));

    auto store = adopt_own(*new Store(move(database), statements));
    store->load();
    return store;
}

Store& Store::the()
{
    static OwnPtr<Store> store;
    if (!store) {
        auto const& data_directory = WindowHost::persistent_data_directory();
        if (!data_directory.has_value()) {
            store = create_transient();
        } else if (auto created = create(*data_directory); created.is_error()) {
            dbgln("Themes and scripts will not be kept this session: {}", created.error());
            store = create_transient();
        } else {
            store = created.release_value();
        }
    }
    return *store;
}

void Store::load()
{
    std::vector<Item> items;
    auto result = m_database->try_execute_bound_statement(
        m_statements.select_items,
        [](auto&) -> ErrorOr<void> { return {}; },
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            // NB: A row that can't be read is skipped, so that it never costs the person the items after it.
            auto id = row.read_integer<i64>("id"sv);
            auto kind = row.read_text("kind"sv, MAXIMUM_SHORT_TEXT_BYTES);
            auto source = row.read_text("source"sv, MAXIMUM_TEXT_BYTES);
            auto enabled = row.read_bool("enabled"sv);
            auto made_by = row.read_text("made_by"sv, MAXIMUM_SHORT_TEXT_BYTES);
            auto created_at = row.read_integer<i64>("created_at"sv);
            auto updated_at = row.read_integer<i64>("updated_at"sv);
            if (id.is_error() || kind.is_error() || source.is_error() || enabled.is_error() || made_by.is_error() || created_at.is_error() || updated_at.is_error()) {
                // NB: A row that is kept but not understood must not be written over.
                m_can_write = false;
                return {};
            }
            Item item;
            item.id = id.value();
            item.kind = kind.value() == "script"sv ? Kind::Script : Kind::Theme;
            item.source = to_std_string(source.value());
            item.enabled = enabled.value();
            item.made_by = to_std_string(made_by.value());
            item.created_at_ms = created_at.value();
            item.updated_at_ms = updated_at.value();
            items.push_back(move(item));
            return {};
        });
    if (result.is_error()) {
        dbgln("SiteCustomizationsStore: failed to load the items: {}", result.error());
        m_can_write = false;
    }

    auto item_for = [&](i64 id) -> Item* {
        for (auto& item : items) {
            if (item.id == id)
                return &item;
        }
        return nullptr;
    };

    result = m_database->try_execute_bound_statement(
        m_statements.select_versions,
        [](auto&) -> ErrorOr<void> { return {}; },
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            auto id = row.read_integer<i64>("id"sv);
            auto item_id = row.read_integer<i64>("item_id"sv);
            auto source = row.read_text("source"sv, MAXIMUM_TEXT_BYTES);
            auto made_by = row.read_text("made_by"sv, MAXIMUM_SHORT_TEXT_BYTES);
            auto made_at = row.read_integer<i64>("made_at"sv);
            if (id.is_error() || item_id.is_error() || source.is_error() || made_by.is_error() || made_at.is_error()) {
                m_can_write = false;
                return {};
            }
            if (auto* item = item_for(item_id.value()))
                item->versions.push_back({ id.value(), to_std_string(source.value()), to_std_string(made_by.value()), made_at.value() });
            return {};
        });
    if (result.is_error()) {
        dbgln("SiteCustomizationsStore: failed to load the versions: {}", result.error());
        m_can_write = false;
    }

    result = m_database->try_execute_bound_statement(
        m_statements.select_libraries,
        [](auto&) -> ErrorOr<void> { return {}; },
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            auto item_id = row.read_integer<i64>("item_id"sv);
            auto url = row.read_text("url"sv, MAXIMUM_SHORT_TEXT_BYTES * 4);
            auto body = row.read_text("body"sv, MAXIMUM_TEXT_BYTES);
            if (item_id.is_error() || url.is_error() || body.is_error()) {
                m_can_write = false;
                return {};
            }
            if (auto* item = item_for(item_id.value()))
                item->libraries.emplace_back(to_std_string(url.value()), to_std_string(body.value()));
            return {};
        });
    if (result.is_error()) {
        dbgln("SiteCustomizationsStore: failed to load the libraries: {}", result.error());
        m_can_write = false;
    }

    m_model.load(move(items));
}

Optional<std::string> Store::persist(int64_t id)
{
    auto const* item = m_model.find(id);
    if (!m_database || !item)
        return {};
    if (!m_can_write)
        return std::string("Superbird could not read all of its file of themes and scripts when it started, so this change is kept only until you quit.");

    // NB: One transaction, so that a failed write leaves the item as it was rather than cut short.
    auto result = m_database->transaction([&]() -> ErrorOr<void> {
        TRY(m_database->try_execute_bound_statement(m_statements.replace_item, [&](auto& bind) -> ErrorOr<void> {
            TRY(bind("id"sv, static_cast<i64>(item->id)));
            TRY(bind("kind"sv, item->kind == Kind::Script ? "script"_string : "theme"_string));
            TRY(bind("source"sv, to_ak_string(item->source)));
            TRY(bind("enabled"sv, item->enabled));
            TRY(bind("made_by"sv, to_ak_string(item->made_by)));
            TRY(bind("created_at"sv, static_cast<i64>(item->created_at_ms)));
            TRY(bind("updated_at"sv, static_cast<i64>(item->updated_at_ms)));
            return {};
        }));
        TRY(m_database->try_execute_bound_statement(m_statements.delete_versions, [&](auto& bind) -> ErrorOr<void> {
            return bind("id"sv, static_cast<i64>(item->id));
        }));
        for (auto const& version : item->versions) {
            TRY(m_database->try_execute_bound_statement(m_statements.insert_version, [&](auto& bind) -> ErrorOr<void> {
                TRY(bind("id"sv, static_cast<i64>(version.id)));
                TRY(bind("item_id"sv, static_cast<i64>(item->id)));
                TRY(bind("source"sv, to_ak_string(version.source)));
                TRY(bind("made_by"sv, to_ak_string(version.made_by)));
                TRY(bind("made_at"sv, static_cast<i64>(version.made_at_ms)));
                return {};
            }));
        }
        TRY(m_database->try_execute_bound_statement(m_statements.delete_libraries, [&](auto& bind) -> ErrorOr<void> {
            return bind("id"sv, static_cast<i64>(item->id));
        }));
        i64 position = 0;
        for (auto const& [url, body] : item->libraries) {
            TRY(m_database->try_execute_bound_statement(m_statements.insert_library, [&](auto& bind) -> ErrorOr<void> {
                TRY(bind("item_id"sv, static_cast<i64>(item->id)));
                TRY(bind("position"sv, position));
                TRY(bind("url"sv, to_ak_string(url)));
                TRY(bind("body"sv, to_ak_string(body)));
                return {};
            }));
            ++position;
        }
        return {};
    });
    if (result.is_error()) {
        dbgln("SiteCustomizationsStore: failed to save an item: {}", result.error());
        return std::string("This change could not be written to disk, so it is kept only until you quit.");
    }
    return {};
}

Outcome Store::persisted(Outcome outcome)
{
    if (!outcome.ok())
        return outcome;
    auto problem = persist(outcome.id);
    notify();
    // NB: The change is made and applied either way, so the caller goes on; it tells the person it may not last.
    if (problem.has_value())
        outcome.warning = problem.release_value();
    return outcome;
}

std::string Store::forget(int64_t id)
{
    if (!m_database)
        return {};
    if (!m_can_write)
        return "Superbird could not read all of its file of themes and scripts when it started, so this comes back after you quit.";
    auto result = m_database->transaction([&]() -> ErrorOr<void> {
        for (auto statement : { m_statements.delete_item, m_statements.delete_versions, m_statements.delete_libraries }) {
            TRY(m_database->try_execute_bound_statement(statement, [&](auto& bind) -> ErrorOr<void> {
                return bind("id"sv, static_cast<i64>(id));
            }));
        }
        return {};
    });
    if (result.is_error()) {
        dbgln("SiteCustomizationsStore: failed to delete an item: {}", result.error());
        return "This could not be deleted from disk, so it comes back after you quit.";
    }
    return {};
}

size_t Store::add_observer(Function<void()> observer)
{
    auto id = m_next_observer_id++;
    m_observers.append({ id, move(observer) });
    return id;
}

void Store::remove_observer(size_t id)
{
    m_observers.remove_all_matching([&](auto const& entry) { return entry.first == id; });
}

void Store::notify()
{
    // NB: An observer may add or remove observers, so it runs from a copy of the list's ids.
    Vector<size_t> ids;
    for (auto const& entry : m_observers)
        ids.append(entry.first);
    for (auto id : ids) {
        for (auto& entry : m_observers) {
            if (entry.first == id) {
                entry.second();
                break;
            }
        }
    }
}

Outcome Store::install(Kind kind, std::string source, std::string made_by, bool switched_off)
{
    auto outcome = m_model.add_or_replace(kind, move(source), move(made_by), now_ms());
    if (outcome.ok() && switched_off)
        m_model.set_enabled(outcome.id, false);
    return persisted(move(outcome));
}

Outcome Store::update(int64_t id, std::string source, std::string made_by, bool switched_off)
{
    auto outcome = m_model.update(id, move(source), move(made_by), now_ms());
    if (outcome.ok() && switched_off)
        m_model.set_enabled(outcome.id, false);
    return persisted(move(outcome));
}

Outcome Store::restore(int64_t id, int64_t version_id, std::string made_by)
{
    return persisted(m_model.restore(id, version_id, move(made_by), now_ms()));
}

void Store::set_enabled(int64_t id, bool enabled)
{
    if (m_model.set_enabled(id, enabled)) {
        (void)persist(id);
        notify();
    }
}

std::string Store::remove(int64_t id)
{
    std::string warning;
    if (m_model.remove(id)) {
        warning = forget(id);
        notify();
    }
    return warning;
}

Outcome Store::set_libraries(int64_t id, std::vector<std::pair<std::string, std::string>> libraries)
{
    if (!m_model.set_libraries(id, move(libraries)))
        return { id, "That item is gone." };
    return persisted({ id, {} });
}

}
