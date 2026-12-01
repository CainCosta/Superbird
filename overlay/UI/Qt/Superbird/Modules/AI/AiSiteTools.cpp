/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// The tools of the connection that read, try and keep a person's themes and scripts (SUPE-4, piece 2). Themes save
// without asking; scripts, which run code in the page on every visit, wait for the person's yes in Superbird.

#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageInspect.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>

#ifdef SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS
#    include <UI/Qt/BrowserWindow.h>
#    include <UI/Qt/RemoteView.h>
#    include <UI/Qt/Superbird/Core/Confirm.h>
#    include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#    include <UI/Qt/Tab.h>

#    include <QTimer>

#    include <memory>
#endif

namespace Superbird {

using namespace Ai;

#ifndef SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS

bool AiService::run_site_tool(std::string const& name, Json const&, std::string const&, Done done)
{
    auto const* spec = find_tool(name);
    if (!spec || (spec->group != ToolGroup::Site && spec->group != ToolGroup::SiteRead))
        return false;
    if (name == "site_guide") {
        done(ToolResult::text("Themes and Scripts is not part of this Superbird, so there is nothing to make."));
        return true;
    }
    done(ToolResult::error("Themes and Scripts is not part of this Superbird."));
    return true;
}

void AiService::end_trial() { }

#else

namespace Sc = Web::Superbird::SiteCustomization;
using namespace SiteCustomizations;

// How long a try stays on the page when nobody ends it.
static constexpr int TRIAL_LIMIT_MS = 10 * 60'000;
// How long the person has to answer the question about saving a script.
static constexpr int SAVE_QUESTION_TIMEOUT_MS = 60'000;
static constexpr int PROBE_TIMEOUT_MS = 8000;
// How much of a script the question shows; the person can read the rest in Themes and Scripts after it is saved.
static constexpr size_t QUESTION_CODE_CHARACTERS = 900;

static std::string to_std(String const& text)
{
    return std::string(text.bytes_as_string_view().characters_without_null_termination(), text.bytes().size());
}

static bool is_web_address(std::string const& address)
{
    return address.starts_with("http://") || address.starts_with("https://");
}

static std::string made_by(std::string const& app_name)
{
    return "ai:" + app_name;
}

static std::vector<std::string> sites_of(Sc::Parsed const& parsed)
{
    std::vector<Sc::UrlPattern> patterns;
    if (parsed.kind == Sc::Kind::Theme) {
        for (auto const& section : parsed.sections)
            patterns.insert(patterns.end(), section.patterns.begin(), section.patterns.end());
    } else {
        patterns = parsed.includes;
    }
    std::vector<std::string> sites;
    for (auto const& pattern : patterns)
        sites.push_back(pattern.kind == Sc::PatternKind::All ? std::string("All sites") : pattern.value);
    return sites;
}

// Whether a theme or script runs on an address.
static bool applies_to(Sc::Parsed const& parsed, std::string const& address)
{
    if (parsed.kind == Sc::Kind::Script)
        return Sc::applies(parsed.includes, parsed.excludes, address);
    for (auto const& section : parsed.sections) {
        if (Sc::applies(section.patterns, {}, address))
            return true;
    }
    return false;
}

static Json string_list(std::vector<std::string> const& values)
{
    auto list = Json::array();
    for (auto const& value : values)
        list.append(Json::string(value));
    return list;
}

static std::optional<std::string> site_module_problem()
{
    if (!ModuleRegistry::the().is_enabled(SiteCustomizationsModule::MODULE_ID))
        return std::string("Themes and Scripts is turned off in Superbird settings, in the Superbird section.");
    return std::nullopt;
}

// MARK: Reading a page's elements

// The page runs in another process than this one, so the elements are read from the page's own HTML, which the browser
// serializes for Reader View. No script of an AI, or of Superbird's, runs in the page for this.
void AiService::with_page_inspector(Json const& arguments, std::string const& app_name, std::function<void(PageInspector&, Done)> use, Done done)
{
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    mark_driven(*target->tab, app_name);
    target->tab->ensure_loaded();
    auto answered = std::make_shared<bool>(false);
    auto finish_once = [answered, done](ToolResult result) {
        if (*answered)
            return;
        *answered = true;
        done(std::move(result));
    };
    auto promise = target->tab->view().request_reader_document();
    promise->when_resolved([use, finish_once](String& html) {
        PageInspector inspector(std::string_view(html.bytes_as_string_view().characters_without_null_termination(), html.bytes().size()));
        use(inspector, finish_once);
    });
    promise->when_rejected([finish_once](Error const&) {
        finish_once(ToolResult::error("The page did not answer. It may still be loading; try again in a moment."));
    });
    QTimer::singleShot(PROBE_TIMEOUT_MS, this, [finish_once] {
        finish_once(ToolResult::error("The page did not answer. It may still be loading; try again in a moment."));
    });
}

static ToolResult to_result(PageInspector::Answer answer)
{
    return answer.error.empty() ? ToolResult::text(std::move(answer.text)) : ToolResult::error(std::move(answer.error));
}

void AiService::inspect_page(Json const& arguments, std::string const& app_name, Done done)
{
    auto selector = arguments.string_at("selector").value_or("");
    auto depth = static_cast<int>(std::clamp<int64_t>(arguments.integer_at("depth").value_or(3), 1, 6));
    with_page_inspector(arguments, app_name, [selector, depth](PageInspector& inspector, Done done) { done(to_result(inspector.outline(selector, depth))); }, std::move(done));
}

void AiService::computed_style(Json const& arguments, std::string const& app_name, Done done)
{
    auto selector = arguments.string_at("selector").value_or("");
    auto properties = arguments.string_at("properties").value_or("");
    with_page_inspector(arguments, app_name, [selector, properties](PageInspector& inspector, Done done) { done(to_result(inspector.declared_style(selector, properties))); }, std::move(done));
}

// MARK: Reading what is kept

void AiService::list_customizations(Json const& arguments, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    auto kind = arguments.string_at("kind");
    auto address = arguments.string_at("url");
    auto list = Json::array();
    for (auto const& item : Store::the().model().items()) {
        if (kind && (*kind == "theme") != (item.kind == Sc::Kind::Theme))
            continue;
        auto parsed = Sc::parse(item.kind, item.source);
        if (address && (!parsed.error.empty() || !applies_to(parsed, *address)))
            continue;
        auto entry = Json::object();
        entry.set("id", Json::integer(item.id));
        entry.set("kind", Json::string(item.kind == Sc::Kind::Theme ? "theme" : "script"));
        entry.set("name", Json::string(parsed.error.empty() ? parsed.name : "(unreadable)"));
        entry.set("enabled", Json::boolean(item.enabled));
        entry.set("made_by", Json::string(item.made_by));
        entry.set("sites", string_list(sites_of(parsed)));
        list.append(std::move(entry));
    }
    auto result = Json::object();
    result.set("customizations", std::move(list));
    done(ToolResult::text(result.serialize()));
}

void AiService::get_customization(Json const& arguments, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    auto id = arguments.integer_at("id").value_or(0);
    auto const* item = Store::the().model().find(id);
    if (!item) {
        done(ToolResult::error("There is no theme or script with that id."));
        return;
    }
    auto parsed = Sc::parse(item->kind, item->source);
    auto versions = Json::array();
    for (auto const& version : item->versions) {
        auto entry = Json::object();
        entry.set("id", Json::integer(version.id));
        entry.set("made_by", Json::string(version.made_by));
        entry.set("made_at_ms", Json::integer(version.made_at_ms));
        versions.append(std::move(entry));
    }
    auto result = Json::object();
    result.set("id", Json::integer(item->id));
    result.set("kind", Json::string(item->kind == Sc::Kind::Theme ? "theme" : "script"));
    result.set("name", Json::string(parsed.name));
    result.set("enabled", Json::boolean(item->enabled));
    result.set("made_by", Json::string(item->made_by));
    result.set("sites", string_list(sites_of(parsed)));
    result.set("source", Json::string(item->source));
    result.set("earlier_versions", std::move(versions));
    done(ToolResult::text(result.serialize()));
}

void AiService::site_guide(Json const& arguments, Done done)
{
    auto topic = arguments.string_at("topic").value_or("overview");
    auto text = site_guide_text(topic);
    if (text.empty()) {
        done(ToolResult::error("There is no guide named " + topic + ". The topics are overview, make-a-theme and make-a-script."));
        return;
    }
    done(ToolResult::text(std::move(text)));
}

// MARK: Trying

void AiService::end_trial()
{
    if (!m_trial)
        return;
    auto trial = std::move(*m_trial);
    m_trial.reset();
    if (m_trial_timer)
        m_trial_timer->stop();
    SiteCustomizationsModule::set_trial({});
    // A script has already run in the page, so only a reload takes it away.
    if (trial.is_script && trial.tab)
        trial.tab->view().reload();
}

void AiService::try_customization(bool is_script, Json const& arguments, std::string const& app_name, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    if (!m_trial && SiteCustomizationsModule::has_trial()) {
        done(ToolResult::error("The person is trying a theme or script of their own right now. Wait for them to finish."));
        return;
    }
    std::string problem;
    auto target = resolve_tab(arguments, problem);
    if (!target.has_value()) {
        done(ToolResult::error(problem));
        return;
    }
    auto address = to_std(target->tab->url().serialize());
    if (!is_web_address(address)) {
        done(ToolResult::error("Themes and scripts apply only to web pages (http and https), and this tab is not one."));
        return;
    }
    auto kind = is_script ? Sc::Kind::Script : Sc::Kind::Theme;
    auto source = arguments.string_at("source").value_or("");
    auto parsed = Sc::parse(kind, source);
    if (!parsed.error.empty()) {
        done(ToolResult::error(parsed.error));
        return;
    }
    if (!applies_to(parsed, address)) {
        done(ToolResult::error("This " + std::string(is_script ? "script" : "theme") + " does not apply to the tab's address, " + address + ". Check its " + (is_script ? "@match and @include lines." : "@-moz-document rules.")));
        return;
    }
    mark_driven(*target->tab, app_name);

    QPointer<Ladybird::Tab> tab = target->tab;
    auto start = [this, tab, is_script, parsed, done](std::string composed) {
        if (!tab) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        end_trial();
        SiteCustomizationsModule::set_trial(SiteCustomizationsModule::trial_entries(parsed, std::move(composed)));
        m_trial = Trial { tab, is_script };
        if (!m_trial_timer) {
            m_trial_timer = new QTimer(this);
            m_trial_timer->setSingleShot(true);
            connect(m_trial_timer, &QTimer::timeout, this, [this] { end_trial(); });
        }
        m_trial_timer->start(TRIAL_LIMIT_MS);
        if (is_script)
            tab->view().reload();
        done(ToolResult::text(is_script ? "The script is running on the tab, which is reloading. Nothing is saved. Call end_try when you are done." : "The theme is showing on the tab. Nothing is saved. Call end_try when you are done."));
    };
    if (!is_script) {
        start({});
        return;
    }

    // A script is never run on a page that has a password field, since page script can read it.
    fetch_tree(*target->tab, [tab, parsed, done, start](std::optional<PageTree> page) {
        if (!page) {
            done(ToolResult::error("The page did not answer. It may still be loading; try again in a moment."));
            return;
        }
        for (auto const& node : page->nodes()) {
            if (node.is_password) {
                done(ToolResult::error("This page has a password field. Scripts are not tried on pages with one."));
                return;
            }
        }
        gather_libraries(parsed.requires_, {}, [parsed, done, start](bool ok, Libraries libraries, std::string error) {
            if (!ok) {
                done(ToolResult::error(error));
                return;
            }
            std::vector<std::string> sources;
            for (auto const& library : libraries)
                sources.push_back(library.second);
            start(Sc::compose_script(parsed, sources));
        });
    });
}

void AiService::end_try(Done done)
{
    if (!m_trial) {
        done(ToolResult::text("Nothing was being tried."));
        return;
    }
    end_trial();
    done(ToolResult::text("The try is over."));
}

// MARK: Keeping

// Asks the person, in the window they are using, before an AI keeps or switches on a script. It shows the sites and
// the start of the code. Nothing happens if they do not answer.
void AiService::ask_about_script(std::string const& app_name, std::string const& question, Sc::Parsed const& parsed, std::string const& source, std::string const& accept_text, std::function<void()> go, Done done)
{
    auto* window = front_window();
    if (!window) {
        done(ToolResult::error("There is no normal window open to ask the person in."));
        return;
    }
    std::string sites;
    auto list = sites_of(parsed);
    for (size_t index = 0; index < list.size() && index < 6; ++index)
        sites += (index ? ", " : "") + list[index];
    if (list.size() > 6)
        sites += ", and " + std::to_string(list.size() - 6) + " more";
    std::string libraries;
    for (auto const& library : parsed.requires_)
        libraries += "\n  " + library;
    // Cut on a character boundary so the excerpt stays valid UTF-8.
    size_t code_end = std::min<size_t>(parsed.script_body.size(), QUESTION_CODE_CHARACTERS);
    while (code_end > 0 && code_end < parsed.script_body.size() && (static_cast<unsigned char>(parsed.script_body[code_end]) & 0xC0) == 0x80)
        --code_end;
    auto code = parsed.script_body.substr(0, code_end);
    if (code_end < parsed.script_body.size())
        code += "\n…";

    auto body = QString("%1 wants to %2 “%3”.\nIt runs in the page on: %4.")
                    .arg(QString::fromStdString(app_name), QString::fromStdString(question), QString::fromStdString(parsed.name), QString::fromStdString(sites));
    if (!libraries.empty())
        body += "\nIt loads: " + QString::fromStdString(libraries);
    body += "\n\nThe code:\n" + QString::fromStdString(code);
    body += "\n\nYou can switch it off or restore an earlier version in Themes and Scripts.";
    (void)source;

    auto settled = std::make_shared<bool>(false);
    auto generation = m_stop_generation;
    ask_to_confirm(*window, QString("Let %1 use a script?").arg(QString::fromStdString(app_name)), body, QString::fromStdString(accept_text),
        [this, settled, generation, go = std::move(go), done] {
            if (*settled)
                return;
            *settled = true;
            // NB: Stop takes back every call in progress, so an answer that comes after it must not save anything.
            if (generation != m_stop_generation)
                return;
            go();
        });
    QTimer::singleShot(SAVE_QUESTION_TIMEOUT_MS, this, [settled, done] {
        if (*settled)
            return;
        *settled = true;
        done(ToolResult::error("The person did not allow it, so nothing was saved. Do not ask again unless they ask you to."));
    });
}

void AiService::save_customization(bool is_script, Json const& arguments, std::string const& app_name, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    auto kind = is_script ? Sc::Kind::Script : Sc::Kind::Theme;
    auto source = arguments.string_at("source").value_or("");
    auto id = arguments.integer_at("id");
    auto parsed = Sc::parse(kind, source);
    if (!parsed.error.empty()) {
        done(ToolResult::error(parsed.error));
        return;
    }
    Libraries held;
    if (id) {
        auto const* item = Store::the().model().find(*id);
        if (!item || item->kind != kind) {
            done(ToolResult::error(std::string("There is no ") + (is_script ? "script" : "theme") + " with that id."));
            return;
        }
        held = item->libraries;
    }
    auto author = made_by(app_name);

    auto save = [parsed, source, id, kind, author, held, done]() mutable {
        auto keep = [source, id, kind, author, name = parsed.name, done](bool ok, Libraries libraries, std::string error) {
            if (!ok) {
                done(ToolResult::error(error));
                return;
            }
            auto& store = Store::the();
            auto outcome = id ? store.update(*id, source, author) : store.install(kind, source, author);
            if (!outcome.ok()) {
                done(ToolResult::error(outcome.error));
                return;
            }
            store.set_libraries(outcome.id, std::move(libraries));
            done(ToolResult::text("Saved " + std::string(kind == Sc::Kind::Theme ? "theme" : "script") + " “" + name + "” with id " + std::to_string(outcome.id) + ". The person can switch it off or restore an earlier version in Themes and Scripts."));
        };
        gather_libraries(parsed.requires_, held, std::move(keep));
    };
    if (!is_script) {
        save();
        return;
    }
    ask_about_script(app_name, id ? "change the script" : "save the script", parsed, source, "Save script", std::move(save), done);
}

void AiService::set_customization_enabled(Json const& arguments, std::string const& app_name, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    auto id = arguments.integer_at("id").value_or(0);
    auto enabled = arguments.find("enabled") && arguments.find("enabled")->as_boolean();
    auto const* item = Store::the().model().find(id);
    if (!item) {
        done(ToolResult::error("There is no theme or script with that id."));
        return;
    }
    auto apply = [id, enabled, done] {
        Store::the().set_enabled(id, enabled);
        done(ToolResult::text(enabled ? "Switched on." : "Switched off."));
    };
    // Switching a script on starts code running on every visit, so it asks like saving one does.
    if (enabled && item->kind == Sc::Kind::Script && !item->enabled) {
        auto parsed = Sc::parse(Sc::Kind::Script, item->source);
        ask_about_script(app_name, "switch on the script", parsed, item->source, "Switch on", std::move(apply), done);
        return;
    }
    apply();
}

bool AiService::run_site_tool(std::string const& name, Json const& arguments, std::string const& app_name, Done done)
{
    if (name == "list_customizations")
        list_customizations(arguments, std::move(done));
    else if (name == "get_customization")
        get_customization(arguments, std::move(done));
    else if (name == "inspect_page")
        inspect_page(arguments, app_name, std::move(done));
    else if (name == "computed_style")
        computed_style(arguments, app_name, std::move(done));
    else if (name == "site_guide")
        site_guide(arguments, std::move(done));
    else if (name == "try_theme")
        try_customization(false, arguments, app_name, std::move(done));
    else if (name == "try_script")
        try_customization(true, arguments, app_name, std::move(done));
    else if (name == "end_try")
        end_try(std::move(done));
    else if (name == "save_theme")
        save_customization(false, arguments, app_name, std::move(done));
    else if (name == "save_script")
        save_customization(true, arguments, app_name, std::move(done));
    else if (name == "set_enabled")
        set_customization_enabled(arguments, app_name, std::move(done));
    else
        return false;
    return true;
}

#endif

}
