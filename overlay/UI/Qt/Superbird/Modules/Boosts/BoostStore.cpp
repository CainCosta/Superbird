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
#include <LibWebView/Application.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/Boosts/BoostPattern.h>
#include <UI/Qt/Superbird/Modules/Boosts/BoostStore.h>

#include <algorithm>

namespace Superbird {

static constexpr auto BOOSTS_STORE_NAME = "Boosts"sv;
static constexpr size_t MAXIMUM_PATTERN_BYTES = 300;
static constexpr size_t MAXIMUM_AUTHOR_BYTES = 200;

static std::string to_std_string(StringView text)
{
    return std::string(text.characters_without_null_termination(), text.length());
}

static StringView to_string_view(std::string const& text)
{
    return StringView { text.data(), text.size() };
}

static ErrorOr<String> to_ak_string(std::string const& text)
{
    return String::from_utf8(to_string_view(text));
}

static i64 now_ms()
{
    return UnixDateTime::now().milliseconds_since_epoch();
}

BoostStore::BoostStore(NonnullRefPtr<Database::Database> database, Statements statements)
    : m_database(move(database))
    , m_statements(statements)
{
}

NonnullOwnPtr<BoostStore> BoostStore::create_transient()
{
    return adopt_own(*new BoostStore());
}

ErrorOr<NonnullOwnPtr<BoostStore>> BoostStore::create(ByteString const& data_directory)
{
    auto database = TRY(Database::Database::create(data_directory, BOOSTS_STORE_NAME));
    TRY(database->set_busy_timeout(2000));

    auto migrations = to_array<Database::Migration>({
        {
            .version = 1,
            .sql = R"#(
                CREATE TABLE IF NOT EXISTS Boosts (
                    pattern TEXT PRIMARY KEY,
                    css TEXT NOT NULL,
                    enabled INTEGER NOT NULL,
                    author TEXT NOT NULL,
                    updated_at INTEGER NOT NULL
                );
                CREATE TABLE IF NOT EXISTS BoostVersions (
                    id INTEGER PRIMARY KEY AUTOINCREMENT,
                    pattern TEXT NOT NULL,
                    css TEXT NOT NULL,
                    enabled INTEGER NOT NULL,
                    author TEXT NOT NULL,
                    updated_at INTEGER NOT NULL
                );
                CREATE INDEX IF NOT EXISTS BoostVersionsByPattern ON BoostVersions (pattern, id);
            )#",
            .backfill = {},
        },
    });
    if (TRY(database->migrate(BOOSTS_STORE_NAME, migrations)) != Database::MigrationOutcome::Success)
        return Error::from_string_literal("Boosts database was created by a newer Superbird version");

    Statements statements {};
    statements.select_boosts = TRY(database->prepare_statement("SELECT pattern, css, enabled, author, updated_at FROM Boosts ORDER BY pattern;"sv));
    statements.upsert_boost = TRY(database->prepare_statement("INSERT OR REPLACE INTO Boosts (pattern, css, enabled, author, updated_at) VALUES (:pattern, :css, :enabled, :author, :updated_at);"sv));
    statements.delete_boost = TRY(database->prepare_statement("DELETE FROM Boosts WHERE pattern = :pattern;"sv));
    statements.set_enabled = TRY(database->prepare_statement("UPDATE Boosts SET enabled = :enabled WHERE pattern = :pattern;"sv));
    statements.insert_version = TRY(database->prepare_statement("INSERT INTO BoostVersions (pattern, css, enabled, author, updated_at) VALUES (:pattern, :css, :enabled, :author, :updated_at);"sv));
    statements.select_versions = TRY(database->prepare_statement("SELECT pattern, css, enabled, author, updated_at FROM BoostVersions ORDER BY pattern, id;"sv));
    statements.delete_latest_version = TRY(database->prepare_statement("DELETE FROM BoostVersions WHERE id = (SELECT MAX(id) FROM BoostVersions WHERE pattern = :pattern);"sv));
    statements.trim_versions = TRY(database->prepare_statement("DELETE FROM BoostVersions WHERE pattern = :pattern AND id NOT IN (SELECT id FROM BoostVersions WHERE pattern = :pattern ORDER BY id DESC LIMIT :keep);"sv));
    statements.delete_versions = TRY(database->prepare_statement("DELETE FROM BoostVersions WHERE pattern = :pattern;"sv));

    auto store = adopt_own(*new BoostStore(move(database), statements));
    store->load();
    return store;
}

BoostStore& BoostStore::the()
{
    static OwnPtr<BoostStore> store;
    if (!store) {
        auto const& data_directory = WindowHost::persistent_data_directory();
        if (!data_directory.has_value()) {
            store = create_transient();
        } else if (auto created = create(*data_directory); created.is_error()) {
            dbgln("Boosts will not be kept this session: {}", created.error());
            store = create_transient();
        } else {
            store = created.release_value();
        }
    }
    return *store;
}

static ErrorOr<Boost> read_boost(Database::ResultRow& row)
{
    Boost boost;
    boost.pattern = to_std_string(TRY(row.read_text("pattern"sv, MAXIMUM_PATTERN_BYTES)));
    boost.css = to_std_string(TRY(row.read_text("css"sv, Boosts::MAXIMUM_CSS_BYTES)));
    boost.enabled = TRY(row.read_bool("enabled"sv));
    boost.author = to_std_string(TRY(row.read_text("author"sv, MAXIMUM_AUTHOR_BYTES)));
    boost.updated_at_ms = TRY(row.read_integer<i64>("updated_at"sv));
    return boost;
}

void BoostStore::load()
{
    m_boosts.clear();
    m_versions.clear();

    auto result = m_database->try_execute_bound_statement(
        m_statements.select_boosts,
        [](auto&) -> ErrorOr<void> { return {}; },
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            // NB: A row that can't be read is skipped, so it never costs the user the Boosts after it.
            if (auto boost = read_boost(row); !boost.is_error())
                m_boosts.push_back(boost.release_value());
            return {};
        });
    if (result.is_error())
        dbgln("BoostStore: failed to load the Boosts: {}", result.error());

    result = m_database->try_execute_bound_statement(
        m_statements.select_versions,
        [](auto&) -> ErrorOr<void> { return {}; },
        [&](Database::ResultRow& row) -> ErrorOr<void> {
            if (auto boost = read_boost(row); !boost.is_error())
                m_versions[boost.value().pattern].push_back(boost.release_value());
            return {};
        });
    if (result.is_error())
        dbgln("BoostStore: failed to load earlier Boost styles: {}", result.error());
}

Boost const* BoostStore::find(std::string const& pattern) const
{
    auto it = std::find_if(m_boosts.begin(), m_boosts.end(), [&](auto const& boost) { return boost.pattern == pattern; });
    return it == m_boosts.end() ? nullptr : &*it;
}

Boost* BoostStore::find_mutable(std::string const& pattern)
{
    return const_cast<Boost*>(find(pattern));
}

std::vector<Boost const*> BoostStore::boosts_for_host(std::string const& host) const
{
    std::vector<Boost const*> result;
    for (auto const& boost : m_boosts) {
        if (Boosts::site_pattern_matches(boost.pattern, host))
            result.push_back(&boost);
    }
    // Wildcards first, broadest (shortest domain) first, then the host itself, as pages apply them.
    std::stable_sort(result.begin(), result.end(), [](Boost const* a, Boost const* b) {
        bool a_wild = a->pattern.starts_with("*."), b_wild = b->pattern.starts_with("*.");
        if (a_wild != b_wild)
            return a_wild;
        return a->pattern.size() < b->pattern.size();
    });
    return result;
}

bool BoostStore::write_boost(Boost const& boost)
{
    if (!m_database)
        return true;
    auto result = m_database->try_execute_bound_statement(m_statements.upsert_boost, [&](auto& bind) -> ErrorOr<void> {
        TRY(bind("pattern"sv, TRY(to_ak_string(boost.pattern))));
        TRY(bind("css"sv, TRY(to_ak_string(boost.css))));
        TRY(bind("enabled"sv, i64 { boost.enabled ? 1 : 0 }));
        TRY(bind("author"sv, TRY(to_ak_string(boost.author))));
        TRY(bind("updated_at"sv, boost.updated_at_ms));
        return {};
    });
    if (result.is_error()) {
        dbgln("BoostStore: failed to save the Boost for {}: {}", to_string_view(boost.pattern), result.error());
        return false;
    }
    return true;
}

void BoostStore::record_version(Boost const& previous)
{
    auto& versions = m_versions[previous.pattern];
    versions.push_back(previous);
    if (versions.size() > MAXIMUM_VERSIONS)
        versions.erase(versions.begin(), versions.begin() + static_cast<ptrdiff_t>(versions.size() - MAXIMUM_VERSIONS));

    if (!m_database)
        return;
    auto result = m_database->transaction([&]() -> ErrorOr<void> {
        TRY(m_database->try_execute_bound_statement(m_statements.insert_version, [&](auto& bind) -> ErrorOr<void> {
            TRY(bind("pattern"sv, TRY(to_ak_string(previous.pattern))));
            TRY(bind("css"sv, TRY(to_ak_string(previous.css))));
            TRY(bind("enabled"sv, i64 { previous.enabled ? 1 : 0 }));
            TRY(bind("author"sv, TRY(to_ak_string(previous.author))));
            TRY(bind("updated_at"sv, previous.updated_at_ms));
            return {};
        }));
        TRY(m_database->try_execute_bound_statement(m_statements.trim_versions, [&](auto& bind) -> ErrorOr<void> {
            TRY(bind("pattern"sv, TRY(to_ak_string(previous.pattern))));
            TRY(bind("keep"sv, static_cast<i64>(MAXIMUM_VERSIONS)));
            return {};
        }));
        return {};
    });
    if (result.is_error())
        dbgln("BoostStore: failed to keep the earlier style of {}: {}", to_string_view(previous.pattern), result.error());
}

void BoostStore::forget_latest_version(std::string const& pattern)
{
    auto it = m_versions.find(pattern);
    if (it != m_versions.end() && !it->second.empty())
        it->second.pop_back();
    if (!m_database)
        return;
    auto result = m_database->try_execute_bound_statement(m_statements.delete_latest_version, [&](auto& bind) -> ErrorOr<void> {
        return bind("pattern"sv, TRY(to_ak_string(pattern)));
    });
    if (result.is_error())
        dbgln("BoostStore: failed to drop an earlier style of {}: {}", to_string_view(pattern), result.error());
}

BoostStore::SaveResult BoostStore::save(std::string const& pattern, std::string const& css, bool enabled, std::string const& author, std::string* normalized_pattern)
{
    auto normalized = Boosts::normalize_site_pattern(pattern);
    if (!normalized.has_value() || normalized->size() > MAXIMUM_PATTERN_BYTES)
        return SaveResult::InvalidPattern;
    if (css.size() > Boosts::MAXIMUM_CSS_BYTES)
        return SaveResult::TooLarge;
    if (normalized_pattern)
        *normalized_pattern = *normalized;

    Boost boost {
        .pattern = *normalized,
        .css = css,
        .enabled = enabled,
        .author = author.substr(0, MAXIMUM_AUTHOR_BYTES),
        .updated_at_ms = now_ms(),
    };

    auto* existing = find_mutable(boost.pattern);
    if (existing && existing->css == boost.css && existing->enabled == boost.enabled) {
        m_previews.erase(boost.pattern);
        changed();
        return SaveResult::Saved;
    }
    if (!write_boost(boost))
        return SaveResult::StorageFailed;

    if (existing) {
        if (existing->css != boost.css)
            record_version(*existing);
        *existing = boost;
    } else {
        m_boosts.push_back(boost);
        std::sort(m_boosts.begin(), m_boosts.end(), [](auto const& a, auto const& b) { return a.pattern < b.pattern; });
    }
    m_previews.erase(boost.pattern);
    changed();
    return SaveResult::Saved;
}

bool BoostStore::set_enabled(std::string const& pattern, bool enabled)
{
    auto* boost = find_mutable(pattern);
    if (!boost)
        return false;
    if (boost->enabled == enabled)
        return true;
    if (m_database) {
        auto result = m_database->try_execute_bound_statement(m_statements.set_enabled, [&](auto& bind) -> ErrorOr<void> {
            TRY(bind("enabled"sv, i64 { enabled ? 1 : 0 }));
            TRY(bind("pattern"sv, TRY(to_ak_string(pattern))));
            return {};
        });
        if (result.is_error()) {
            dbgln("BoostStore: failed to switch the Boost for {}: {}", to_string_view(pattern), result.error());
            return false;
        }
    }
    boost->enabled = enabled;
    changed();
    return true;
}

bool BoostStore::remove(std::string const& pattern)
{
    auto it = std::find_if(m_boosts.begin(), m_boosts.end(), [&](auto const& boost) { return boost.pattern == pattern; });
    if (it == m_boosts.end())
        return false;
    if (m_database) {
        auto result = m_database->transaction([&]() -> ErrorOr<void> {
            TRY(m_database->try_execute_bound_statement(m_statements.delete_boost, [&](auto& bind) -> ErrorOr<void> {
                return bind("pattern"sv, TRY(to_ak_string(pattern)));
            }));
            TRY(m_database->try_execute_bound_statement(m_statements.delete_versions, [&](auto& bind) -> ErrorOr<void> {
                return bind("pattern"sv, TRY(to_ak_string(pattern)));
            }));
            return {};
        });
        if (result.is_error()) {
            dbgln("BoostStore: failed to delete the Boost for {}: {}", to_string_view(pattern), result.error());
            return false;
        }
    }
    m_boosts.erase(it);
    m_versions.erase(pattern);
    m_previews.erase(pattern);
    changed();
    return true;
}

size_t BoostStore::version_count(std::string const& pattern) const
{
    auto it = m_versions.find(pattern);
    return it == m_versions.end() ? 0 : it->second.size();
}

bool BoostStore::undo(std::string const& pattern)
{
    auto* boost = find_mutable(pattern);
    auto it = m_versions.find(pattern);
    if (!boost || it == m_versions.end() || it->second.empty())
        return false;

    auto previous = it->second.back();
    previous.enabled = boost->enabled;
    previous.updated_at_ms = now_ms();
    if (!write_boost(previous))
        return false;
    forget_latest_version(pattern);
    *boost = previous;
    m_previews.erase(pattern);
    changed();
    return true;
}

bool BoostStore::set_preview(std::string const& pattern, std::string const& css)
{
    auto normalized = Boosts::normalize_site_pattern(pattern);
    if (!normalized.has_value() || css.size() > Boosts::MAXIMUM_CSS_BYTES)
        return false;
    m_previews[*normalized] = css;
    changed();
    return true;
}

void BoostStore::end_preview(std::string const& pattern)
{
    if (m_previews.erase(pattern) > 0)
        changed();
}

void BoostStore::end_all_previews()
{
    if (m_previews.empty())
        return;
    m_previews.clear();
    changed();
}

u64 BoostStore::add_observer(Function<void()> observer)
{
    auto id = m_next_observer_id++;
    m_observers.set(id, move(observer));
    return id;
}

void BoostStore::remove_observer(u64 id)
{
    m_observers.remove(id);
}

void BoostStore::changed()
{
    apply();
    // NB: Copy the ids first: an observer may add or remove observers.
    Vector<u64> ids;
    for (auto const& it : m_observers)
        ids.append(it.key);
    for (auto id : ids) {
        if (auto observer = m_observers.get(id); observer.has_value())
            (*observer)();
    }
}

void BoostStore::apply()
{
    HashMap<String, String> styles;
    if (ModuleRegistry::the().is_enabled(BOOSTS_MODULE_ID)) {
        auto add = [&](std::string const& pattern, std::string const& css) {
            auto key = to_ak_string(pattern);
            auto value = to_ak_string(css);
            if (!key.is_error() && !value.is_error() && !css.empty())
                styles.set(key.release_value(), value.release_value());
        };
        for (auto const& boost : m_boosts) {
            if (boost.enabled && !m_previews.contains(boost.pattern))
                add(boost.pattern, boost.css);
        }
        for (auto const& [pattern, css] : m_previews)
            add(pattern, css);
    }
    WebView::Application::the().set_site_user_styles(move(styles));
}

}
