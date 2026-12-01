/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/JsonArray.h>
#include <AK/JsonObject.h>
#include <AK/JsonValue.h>
#include <AK/Time.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsPage.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Tab.h>

#include <QFile>
#include <QFileDialog>
#include <QPointer>
#include <QRegularExpression>

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace Superbird {

using namespace SiteCustomizations;
namespace Sc = Web::Superbird::SiteCustomization;

using Libraries = std::vector<std::pair<std::string, std::string>>;

static String to_string(std::string const& text)
{
    return String::from_utf8_with_replacement_character(StringView { text.data(), text.size() });
}

static std::string to_std_string(StringView text)
{
    return std::string(text.characters_without_null_termination(), text.length());
}

static Optional<String> string_field(JsonValue const& data, StringView key)
{
    if (!data.is_object())
        return {};
    auto value = data.as_object().get_string(key);
    if (!value.has_value())
        return {};
    return String { *value };
}

static Optional<int64_t> number_field(JsonValue const& data, StringView key)
{
    if (!data.is_object())
        return {};
    auto value = data.as_object().get_i64(key);
    if (!value.has_value())
        return {};
    return *value;
}

static Optional<Kind> kind_field(JsonValue const& data)
{
    auto kind = string_field(data, "kind"sv);
    if (kind == "theme"sv)
        return Kind::Theme;
    if (kind == "script"sv)
        return Kind::Script;
    return {};
}

static StringView kind_name(Kind kind)
{
    return kind == Kind::Theme ? "theme"sv : "script"sv;
}

static std::string pattern_text(Sc::UrlPattern const& pattern)
{
    return pattern.kind == Sc::PatternKind::All ? std::string("All sites") : pattern.value;
}

// Reads every library a script asks for that the person does not already hold, one after another, since a library may
// itself be large and the list is short. The answer is the libraries in the header's order, or why one was not read.
namespace {

struct Gathering : std::enable_shared_from_this<Gathering> {
    std::vector<std::string> wanted;
    Libraries held;
    Libraries found;
    std::function<void(bool ok, Libraries, std::string error)> done;

    void step(size_t index)
    {
        if (index == wanted.size()) {
            done(true, AK::move(found), {});
            return;
        }
        for (auto const& library : held) {
            if (library.first == wanted[index]) {
                found.push_back(library);
                step(index + 1);
                return;
            }
        }
        fetch_text(wanted[index], [self = shared_from_this(), index](bool ok, std::string text) {
            if (!ok) {
                self->done(false, {}, "The library " + self->wanted[index] + " could not be read: " + text);
                return;
            }
            self->found.emplace_back(self->wanted[index], AK::move(text));
            self->step(index + 1);
        });
    }
};

}

static void gather_libraries(std::vector<std::string> wanted, Libraries held, std::function<void(bool ok, Libraries, std::string error)> done)
{
    auto gathering = std::make_shared<Gathering>();
    gathering->wanted = AK::move(wanted);
    gathering->held = AK::move(held);
    gathering->done = AK::move(done);
    gathering->step(0);
}

void SiteCustomizationsPage::register_page()
{
    Ladybird::Application::web_ui_pages().register_page("customizations"_string, "Themes and Scripts"_string, [](u64 web_ui_id, WebView::IsPrivate is_private) -> NonnullOwnPtr<Ladybird::WebUIPage> {
        return make<SiteCustomizationsPage>(web_ui_id, is_private);
    });
}

SiteCustomizationsPage::SiteCustomizationsPage(u64 web_ui_id, WebView::IsPrivate)
    : WebUIPage(web_ui_id)
{
    m_observer_id = Store::the().add_observer([this] { send_state(); });
}

void SiteCustomizationsPage::stop_trial()
{
    if (!SiteCustomizationsModule::has_trial())
        return;
    SiteCustomizationsModule::set_trial({});
    if (auto* tab = SiteCustomizationsModule::last_web_tab())
        tab->view().reload();
}

SiteCustomizationsPage::~SiteCustomizationsPage()
{
    stop_trial();
    Store::the().remove_observer(m_observer_id);
}

void SiteCustomizationsPage::received_message(String const& name, JsonValue const& data)
{
    auto& store = Store::the();
    if (name == "load"sv) {
        send_state();
    } else if (name == "get"sv) {
        send_item(data);
    } else if (name == "save"sv) {
        save(data);
    } else if (name == "setEnabled"sv) {
        auto id = number_field(data, "id"sv);
        auto enabled = data.is_object() ? data.as_object().get_bool("enabled"sv) : Optional<bool> {};
        if (id.has_value() && enabled.has_value())
            store.set_enabled(*id, *enabled);
    } else if (name == "remove"sv) {
        if (auto id = number_field(data, "id"sv); id.has_value())
            store.remove(*id);
    } else if (name == "restore"sv) {
        auto id = number_field(data, "id"sv);
        auto version = number_field(data, "versionId"sv);
        if (!id.has_value() || !version.has_value())
            return;
        auto outcome = store.restore(*id, *version, SiteCustomizations::MADE_BY_PERSON);
        if (!outcome.ok())
            say(to_string(outcome.error), true);
        else
            send_item(data);
    } else if (name == "export"sv) {
        export_item(data);
    } else if (name == "try"sv) {
        try_on_tab(data);
    } else if (name == "stopTry"sv) {
        stop_trial();
    } else if (name == "installPending"sv) {
        install_pending();
    } else if (name == "cancelPending"sv) {
        SiteCustomizationsModule::set_pending({});
        send_state();
    }
}

void SiteCustomizationsPage::say(String message, bool is_error)
{
    JsonObject object;
    object.set("message"sv, move(message));
    object.set("isError"sv, is_error);
    send_message("note"_string, move(object));
}

static JsonObject describe_item(Item const& item)
{
    auto parsed = Sc::parse(item.kind, item.source);
    JsonObject object;
    object.set("id"sv, item.id);
    object.set("kind"sv, kind_name(item.kind));
    object.set("name"sv, to_string(parsed.name));
    object.set("nameSpace"sv, to_string(parsed.name_space));
    object.set("version"sv, to_string(parsed.version));
    object.set("description"sv, to_string(parsed.description));
    object.set("enabled"sv, item.enabled);
    object.set("madeBy"sv, to_string(item.made_by));
    object.set("updatedAt"sv, item.updated_at_ms);
    object.set("error"sv, to_string(parsed.error));
    JsonArray sites;
    auto add = [&](std::vector<Sc::UrlPattern> const& patterns) {
        for (auto const& pattern : patterns)
            sites.must_append(to_string(pattern_text(pattern)));
    };
    if (item.kind == Kind::Theme) {
        for (auto const& section : parsed.sections)
            add(section.patterns);
    } else {
        add(parsed.includes);
    }
    object.set("sites"sv, move(sites));
    return object;
}

void SiteCustomizationsPage::send_state(Optional<String> note)
{
    JsonObject state;
    JsonArray items;
    for (auto const& item : Store::the().model().items())
        items.must_append(describe_item(item));
    state.set("items"sv, move(items));

    if (auto const& pending = SiteCustomizationsModule::pending(); pending.has_value()) {
        JsonObject object;
        object.set("address"sv, to_string(pending->address));
        object.set("error"sv, to_string(pending->error));
        object.set("source"sv, to_string(pending->source));
        if (pending->error.empty()) {
            auto kind = Sc::kind_of_source(pending->source);
            auto parsed = kind.has_value() ? Sc::parse(*kind, pending->source) : Sc::Parsed {};
            object.set("kind"sv, kind.has_value() ? kind_name(*kind) : ""sv);
            object.set("name"sv, to_string(parsed.name));
            object.set("version"sv, to_string(parsed.version));
            object.set("description"sv, to_string(parsed.description));
            object.set("author"sv, to_string(parsed.author));
            object.set("noFrames"sv, parsed.no_frames);
            object.set("error"sv, kind.has_value() ? to_string(parsed.error) : "This file is neither a UserCSS theme nor a user script."_string);
            JsonArray sites;
            for (auto const& section : parsed.sections) {
                for (auto const& pattern : section.patterns)
                    sites.must_append(to_string(pattern_text(pattern)));
            }
            for (auto const& pattern : parsed.includes)
                sites.must_append(to_string(pattern_text(pattern)));
            object.set("sites"sv, move(sites));
            JsonArray libraries;
            for (auto const& library : parsed.requires_)
                libraries.must_append(to_string(library));
            object.set("libraries"sv, move(libraries));
            auto replaces = kind.has_value() ? Store::the().model().find_by_identity(*kind, parsed.name, parsed.name_space) != nullptr : false;
            object.set("replaces"sv, replaces);
        }
        state.set("pending"sv, move(object));
    }

    if (auto draft = SiteCustomizationsModule::take_draft(); draft.has_value()) {
        JsonObject object;
        object.set("kind"sv, draft->is_script ? "script"sv : "theme"sv);
        object.set("site"sv, to_string(draft->site));
        state.set("draft"sv, move(object));
    }
    if (note.has_value())
        state.set("note"sv, note.release_value());
    send_message("state"_string, move(state));
}

void SiteCustomizationsPage::send_item(JsonValue const& data)
{
    auto id = number_field(data, "id"sv);
    auto const* item = id.has_value() ? Store::the().model().find(*id) : nullptr;
    if (!item)
        return;
    JsonObject object;
    object.set("id"sv, item->id);
    object.set("kind"sv, kind_name(item->kind));
    object.set("source"sv, to_string(item->source));
    JsonArray versions;
    for (auto const& version : item->versions) {
        JsonObject entry;
        entry.set("id"sv, version.id);
        entry.set("madeBy"sv, to_string(version.made_by));
        entry.set("madeAt"sv, version.made_at_ms);
        versions.must_append(move(entry));
    }
    object.set("versions"sv, move(versions));
    send_message("item"_string, move(object));
}

void SiteCustomizationsPage::save(JsonValue const& data)
{
    auto kind = kind_field(data);
    auto source = string_field(data, "source"sv);
    if (!kind.has_value() || !source.has_value())
        return;
    auto id = number_field(data, "id"sv);
    auto text = to_std_string(source->bytes_as_string_view());

    auto parsed = Sc::parse(*kind, text);
    if (!parsed.error.empty()) {
        say(to_string(parsed.error), true);
        return;
    }
    Libraries held;
    if (id.has_value()) {
        if (auto const* item = Store::the().model().find(*id))
            held = item->libraries;
    }
    auto generation = ++m_generation;
    gather_libraries(parsed.requires_, AK::move(held), [this, alive = std::weak_ptr<bool>(m_alive), generation, kind = *kind, id, text = AK::move(text)](bool ok, Libraries libraries, std::string error) {
        if (alive.expired() || generation != m_generation)
            return;
        if (!ok) {
            say(to_string(error), true);
            return;
        }
        auto& store = Store::the();
        auto outcome = id.has_value() ? store.update(*id, text, SiteCustomizations::MADE_BY_PERSON) : store.install(kind, text, SiteCustomizations::MADE_BY_PERSON);
        if (!outcome.ok()) {
            say(to_string(outcome.error), true);
            return;
        }
        store.set_libraries(outcome.id, AK::move(libraries));
        JsonObject saved;
        saved.set("id"sv, outcome.id);
        send_message("saved"_string, move(saved));
    });
}

void SiteCustomizationsPage::install_pending()
{
    auto const& pending = SiteCustomizationsModule::pending();
    if (!pending.has_value() || !pending->error.empty())
        return;
    auto kind = Sc::kind_of_source(pending->source);
    if (!kind.has_value())
        return;
    auto parsed = Sc::parse(*kind, pending->source);
    if (!parsed.error.empty()) {
        say(to_string(parsed.error), true);
        return;
    }
    auto generation = ++m_generation;
    gather_libraries(parsed.requires_, {}, [this, alive = std::weak_ptr<bool>(m_alive), generation, kind = *kind, text = pending->source](bool ok, Libraries libraries, std::string error) {
        if (alive.expired() || generation != m_generation)
            return;
        if (!ok) {
            say(to_string(error), true);
            return;
        }
        auto& store = Store::the();
        auto outcome = store.install(kind, text, SiteCustomizations::MADE_BY_PERSON);
        if (!outcome.ok()) {
            say(to_string(outcome.error), true);
            return;
        }
        store.set_libraries(outcome.id, AK::move(libraries));
        SiteCustomizationsModule::set_pending({});
        send_state("Installed."_string);
    });
}

void SiteCustomizationsPage::export_item(JsonValue const& data)
{
    auto id = number_field(data, "id"sv);
    auto const* item = id.has_value() ? Store::the().model().find(*id) : nullptr;
    if (!item)
        return;
    auto parsed = Sc::parse(item->kind, item->source);
    auto suggested = QString::fromStdString(parsed.name.empty() ? std::string("customization") : parsed.name);
    suggested.replace(QRegularExpression("[^A-Za-z0-9._-]+"), "-");
    suggested += item->kind == Kind::Theme ? ".user.css" : ".user.js";
    auto* window = Ladybird::Application::the().active_window_if_any();
    auto path = QFileDialog::getSaveFileName(window, "Export", suggested);
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate) || file.write(item->source.data(), static_cast<qint64>(item->source.size())) < 0) {
        say("The file could not be written."_string, true);
        return;
    }
    say("Exported."_string, false);
}

// Tries the file on every page it names, without saving it. A theme restyles open pages at once, and a script runs
// the next time a page loads, so the tab last looked at is reloaded for it.
void SiteCustomizationsPage::try_on_tab(JsonValue const& data)
{
    auto kind = kind_field(data);
    auto source = string_field(data, "source"sv);
    if (!kind.has_value() || !source.has_value())
        return;
    auto text = to_std_string(source->bytes_as_string_view());
    auto parsed = Sc::parse(*kind, text);
    if (!parsed.error.empty()) {
        say(to_string(parsed.error), true);
        return;
    }

    auto start = [this, kind = *kind](Sc::Parsed parsed, std::string composed) {
        Sc::Entry entry;
        entry.id = -1;
        entry.kind = kind;
        entry.content = AK::move(composed);
        entry.no_frames = parsed.no_frames;
        std::vector<Sc::Entry> entries;
        if (kind == Kind::Theme) {
            for (auto const& section : parsed.sections) {
                auto section_entry = entry;
                section_entry.includes = section.patterns;
                section_entry.content = Sc::force_important(section.css);
                entries.push_back(AK::move(section_entry));
            }
        } else {
            entry.includes = parsed.includes;
            entry.excludes = parsed.excludes;
            entries.push_back(AK::move(entry));
        }
        SiteCustomizationsModule::set_trial(AK::move(entries));
        if (kind == Kind::Script) {
            if (auto* tab = SiteCustomizationsModule::last_web_tab())
                tab->view().reload();
        }
        say("Trying it on the pages it names. Nothing is saved until you press Save."_string, false);
    };

    if (*kind == Kind::Theme) {
        start(AK::move(parsed), {});
        return;
    }
    auto generation = ++m_generation;
    gather_libraries(parsed.requires_, {}, [this, alive = std::weak_ptr<bool>(m_alive), generation, parsed, start](bool ok, Libraries libraries, std::string error) {
        if (alive.expired() || generation != m_generation)
            return;
        if (!ok) {
            say(to_string(error), true);
            return;
        }
        std::vector<std::string> sources;
        for (auto const& library : libraries)
            sources.push_back(library.second);
        start(parsed, Sc::compose_script(parsed, sources));
    });
}

}
