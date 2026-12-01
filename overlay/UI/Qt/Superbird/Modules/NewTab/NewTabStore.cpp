/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <AK/Format.h>
#include <AK/OwnPtr.h>
#include <LibDatabase/ResultRow.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabStore.h>

#include <algorithm>

namespace Superbird {

static constexpr auto NEW_TAB_STORE_NAME = "NewTab"sv;
static constexpr size_t MAXIMUM_SITE_BYTES = 512;

static std::string to_std_string(StringView text)
{
    return std::string(text.characters_without_null_termination(), text.length());
}

// For a statement that takes no parameters.
static constexpr auto bind_nothing = [](auto&) -> ErrorOr<void> { return {}; };

static StringView to_string_view(std::string const& text)
{
    return StringView { text.data(), text.size() };
}

NewTabStore::NewTabStore(NonnullRefPtr<Database::Database> database, Statements statements)
    : m_database(move(database))
    , m_statements(statements)
{
}

NonnullOwnPtr<NewTabStore> NewTabStore::create_transient()
{
    return adopt_own(*new NewTabStore());
}

ErrorOr<NonnullOwnPtr<NewTabStore>> NewTabStore::create(ByteString const& data_directory)
{
    auto database = TRY(Database::Database::create(data_directory, NEW_TAB_STORE_NAME));
    TRY(database->set_busy_timeout(2000));

    auto migrations = to_array<Database::Migration>({
        {
            .version = 1,
            .sql = R"#(
                CREATE TABLE IF NOT EXISTS PinnedSites (
                    position INTEGER NOT NULL,
                    url TEXT PRIMARY KEY,
                    title TEXT NOT NULL
                );
                CREATE TABLE IF NOT EXISTS HiddenSites (
                    site TEXT PRIMARY KEY
                );
            )#",
            .backfill = {},
        },
    });
    if (TRY(database->migrate(NEW_TAB_STORE_NAME, migrations)) != Database::MigrationOutcome::Success)
        return Error::from_string_literal("New Tab database was created by a newer Superbird version");

    Statements statements {};
    statements.select_pins = TRY(database->prepare_statement("SELECT url, title FROM PinnedSites ORDER BY position;"sv));
    statements.delete_pins = TRY(database->prepare_statement("DELETE FROM PinnedSites;"sv));
    statements.insert_pin = TRY(database->prepare_statement("INSERT OR REPLACE INTO PinnedSites (position, url, title) VALUES (:position, :url, :title);"sv));
    statements.select_hidden = TRY(database->prepare_statement("SELECT site FROM HiddenSites ORDER BY site;"sv));
    statements.insert_hidden = TRY(database->prepare_statement("INSERT OR IGNORE INTO HiddenSites (site) VALUES (:site);"sv));
    statements.delete_hidden = TRY(database->prepare_statement("DELETE FROM HiddenSites;"sv));

    auto store = adopt_own(*new NewTabStore(move(database), statements));
    store->load();
    return store;
}

NewTabStore& NewTabStore::the()
{
    static OwnPtr<NewTabStore> store;
    if (!store) {
        auto const& data_directory = WindowHost::persistent_data_directory();
        if (!data_directory.has_value()) {
            store = create_transient();
        } else if (auto created = create(*data_directory); created.is_error()) {
            dbgln("New Tab changes will not be kept this session: {}", created.error());
            store = create_transient();
        } else {
            store = created.release_value();
        }
    }
    return *store;
}

void NewTabStore::load()
{
    m_pinned.clear();
    m_hidden.clear();

    auto result = m_database->try_execute_bound_statement(
        m_statements.select_pins,
        bind_nothing,
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            // NB: A row that can't be read is skipped, so that it never costs the user the pins after it.
            auto url = row.read_text("url"sv, MAXIMUM_URL_BYTES);
            if (url.is_error())
                return {};
            auto title = row.read_text("title"sv, MAXIMUM_TITLE_BYTES);
            m_pinned.push_back({ .url = to_std_string(url.value()), .title = title.is_error() ? std::string {} : to_std_string(title.value()) });
            return {};
        });
    if (result.is_error())
        dbgln("NewTabStore: failed to load the pinned sites: {}", result.error());

    result = m_database->try_execute_bound_statement(
        m_statements.select_hidden,
        bind_nothing,
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            if (auto site = row.read_text("site"sv, MAXIMUM_SITE_BYTES); !site.is_error())
                m_hidden.push_back(to_std_string(site.value()));
            return {};
        });
    if (result.is_error())
        dbgln("NewTabStore: failed to load the hidden sites: {}", result.error());
}

void NewTabStore::set_pinned_sites(std::vector<NewTab::PinnedSite> pinned)
{
    m_pinned = move(pinned);
    if (!m_database)
        return;

    // NB: One transaction, so that a failed write leaves the pins as they were rather than cut short.
    auto result = m_database->transaction([&]() -> ErrorOr<void> {
        TRY(m_database->try_execute_bound_statement(m_statements.delete_pins, bind_nothing));
        for (size_t position = 0; position < m_pinned.size(); ++position) {
            auto const& pin = m_pinned[position];
            TRY(m_database->try_execute_bound_statement(m_statements.insert_pin, [&](auto& bind) -> ErrorOr<void> {
                TRY(bind("position"sv, static_cast<i64>(position)));
                TRY(bind("url"sv, TRY(String::from_utf8(to_string_view(pin.url)))));
                TRY(bind("title"sv, TRY(String::from_utf8(to_string_view(pin.title)))));
                return {};
            }));
        }
        return {};
    });
    if (result.is_error())
        dbgln("NewTabStore: failed to save the pinned sites: {}", result.error());
}

void NewTabStore::hide_site(std::string const& site)
{
    if (site.empty() || std::find(m_hidden.begin(), m_hidden.end(), site) != m_hidden.end())
        return;
    m_hidden.push_back(site);
    if (!m_database)
        return;

    auto result = m_database->try_execute_bound_statement(m_statements.insert_hidden, [&](auto& bind) -> ErrorOr<void> {
        return bind("site"sv, TRY(String::from_utf8(to_string_view(site))));
    });
    if (result.is_error())
        dbgln("NewTabStore: failed to hide a site: {}", result.error());
}

void NewTabStore::show_all_sites()
{
    m_hidden.clear();
    if (!m_database)
        return;

    auto result = m_database->try_execute_bound_statement(m_statements.delete_hidden, bind_nothing);
    if (result.is_error())
        dbgln("NewTabStore: failed to show the hidden sites again: {}", result.error());
}

}
