/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// The tools of the connection that read, try and keep a person's themes and scripts (SUPE-4, piece 2). Themes save
// without asking, and so do scripts: everything an AI keeps shows in Themes and Scripts, to switch off or roll back.

#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageInspect.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>
#include <UI/Qt/Superbird/Modules/AI/Core/ThemeOptions.h>

#ifdef SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS
#    include <LibURL/PublicSuffixData.h>
#    include <UI/Qt/BrowserWindow.h>
#    include <UI/Qt/RemoteView.h>
#    include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#    include <UI/Qt/Superbird/Modules/AI/AiText.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#    include <UI/Qt/Tab.h>

#    include <QTimer>
#    include <algorithm>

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

void AiService::add_offer_host(void const*, int64_t, std::function<bool(ThemeOffer)>) { }
void AiService::remove_offer_host(void const*) { }
void AiService::preview_theme_option(uint64_t, std::optional<size_t>) { }
void AiService::pick_theme_option(uint64_t, size_t, std::function<void(std::optional<std::string>)> done) { done(std::nullopt); }
void AiService::drop_theme_offer(uint64_t) { }

#else

namespace Sc = Web::Superbird::SiteCustomization;
using namespace SiteCustomizations;

// How long a try stays on the page when nobody ends it.
static constexpr int TRIAL_LIMIT_MS = 10 * 60'000;

// Who put the try on the page: an agent's try_theme or try_script, or a preview of an offered option. Anything else in
// the slot is the person's own, from Themes and Scripts, and the AI never replaces or clears it.
static int const s_agent_trial_owner = 1;
static int const s_offer_preview_owner = 2;

static bool person_is_trying()
{
    auto owner = SiteCustomizationsModule::trial_owner();
    return SiteCustomizationsModule::has_trial() && owner != &s_agent_trial_owner && owner != &s_offer_preview_owner;
}

static char const* kind_word(Sc::Kind kind)
{
    return kind == Sc::Kind::Theme ? "theme" : "script";
}

static std::string already_named_text(Sc::Kind kind, std::string const& name, int64_t id)
{
    return std::string("There is already a ") + kind_word(kind) + " named “" + name + "” with id " + std::to_string(id) + ". Pass its id to change it, or give the new one another @name.";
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
    std::vector<std::string> sites;
    for (auto const& pattern : Sc::site_patterns(parsed))
        sites.push_back(pattern.kind == Sc::PatternKind::All ? std::string("All sites") : pattern.value);
    return sites;
}

static Json string_list(std::vector<std::string> const& values)
{
    auto list = Json::array();
    for (auto const& value : values)
        list.append(Json::string(value));
    return list;
}

static constexpr size_t MAX_AI_THEME_SECTIONS = 50;
static constexpr size_t MAX_AI_THEME_CONDITIONS = 200;

static std::optional<std::string> why_ai_theme_sites_are_refused(Sc::UrlPattern const& pattern)
{
    switch (pattern.kind) {
    case Sc::PatternKind::All:
        // NB: Every site is what a domain naming none would take.
        return why_ai_theme_site_is_refused(AiThemeSite::Domain, "");
    case Sc::PatternKind::Domain:
        return why_ai_theme_site_is_refused(AiThemeSite::Domain, pattern.value);
    case Sc::PatternKind::Url:
        return why_ai_theme_site_is_refused(AiThemeSite::Url, pattern.value);
    case Sc::PatternKind::UrlPrefix:
        return why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, pattern.value);
    case Sc::PatternKind::RegexpAnchored:
        return why_ai_theme_site_is_refused(AiThemeSite::Regexp, pattern.value);
    default:
        return why_ai_theme_site_is_refused(AiThemeSite::Other, pattern.value);
    }
}

// Why an AI may not keep or try this theme: one that applies everywhere, or that loads anything from the network.
static std::optional<std::string> why_ai_theme_is_refused(Sc::Parsed const& parsed)
{
    // NB: Every condition is checked on every page load, so an AI's theme keeps to a reasonable number of them.
    size_t conditions = 0;
    for (auto const& section : parsed.sections)
        conditions += section.patterns.size();
    if (parsed.sections.size() > MAX_AI_THEME_SECTIONS || conditions > MAX_AI_THEME_CONDITIONS)
        return "A theme an AI makes can have at most " + std::to_string(MAX_AI_THEME_SECTIONS) + " @-moz-document blocks and " + std::to_string(MAX_AI_THEME_CONDITIONS) + " site conditions.";
    for (auto const& section : parsed.sections) {
        if (section.patterns.empty())
            return std::string("A theme an AI makes must name its sites: put its rules in @-moz-document domain(\"…\") blocks.");
        for (auto const& pattern : section.patterns) {
            if (auto problem = why_ai_theme_sites_are_refused(pattern))
                return problem;
        }
        if (auto problem = why_ai_theme_css_is_refused(section.css))
            return problem;
    }
    return std::nullopt;
}

static constexpr size_t MAX_AI_SCRIPT_PATTERNS = 200;

// Why an AI may not keep or switch on this script: one that runs on every site, or on sites it does not name. It saves
// without asking, so it keeps to the sites it names, like an AI's theme.
static std::optional<std::string> why_ai_script_is_refused(Sc::Parsed const& parsed)
{
    // NB: Every pattern is checked on every page load, so an AI's script keeps to a reasonable number of them, and to
    //     none a regular expression it wrote could take the browser a long time to match.
    if (parsed.includes.size() + parsed.excludes.size() > MAX_AI_SCRIPT_PATTERNS)
        return "A script an AI makes can have at most " + std::to_string(MAX_AI_SCRIPT_PATTERNS) + " @match, @include and @exclude lines.";
    // NB: A library is code from elsewhere that no one reads before it runs on every visit; an AI's script holds all
    //     its code itself.
    if (!parsed.requires_.empty())
        return std::string("A script an AI saves has no @require: put the code it needs in the script itself.");
    for (auto const& pattern : parsed.excludes) {
        if (pattern.kind == Sc::PatternKind::Regex)
            return std::string("A script an AI makes leaves out sites with @exclude-match or @exclude patterns, not regular expressions.");
    }
    auto is_public_suffix = [](std::string_view host) {
        return URL::PublicSuffixData::is_matching_public_suffix(StringView { host.data(), host.size() }, URL::PublicSuffixData::IncludeStarRule::Yes);
    };
    if (parsed.includes.empty())
        return why_ai_script_site_is_refused(AiScriptSite::Match, "", is_public_suffix);
    for (auto const& pattern : parsed.includes) {
        // NB: Every site is what a match pattern naming none would take.
        if (pattern.kind == Sc::PatternKind::All)
            return why_ai_script_site_is_refused(AiScriptSite::Match, "", is_public_suffix);
        auto kind = pattern.kind == Sc::PatternKind::Match ? AiScriptSite::Match
            : pattern.kind == Sc::PatternKind::Glob        ? AiScriptSite::Glob
                                                            : AiScriptSite::Other;
        if (auto problem = why_ai_script_site_is_refused(kind, pattern.value, is_public_suffix))
            return problem;
    }
    return std::nullopt;
}

static std::optional<std::string> site_module_problem()
{
    if (!ModuleRegistry::the().is_enabled(SiteCustomizationsModule::MODULE_ID))
        return std::string("Themes and Scripts is turned off in Superbird settings, in the Superbird section.");
    return std::nullopt;
}

// MARK: Reading a page's elements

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
    // The person's own themes that apply to the tab, as the page shows them.
    std::vector<std::pair<std::string, std::string>> themes;
    std::string problem;
    if (auto target = resolve_tab(arguments, problem); target.has_value() && !site_module_problem()) {
        auto address = to_std(target->tab->url().serialize());
        for (auto const* item : Store::the().model().active_for(address, Audience::Normal, false)) {
            if (item->kind != Sc::Kind::Theme)
                continue;
            auto parsed = Sc::parse(item->kind, item->source);
            for (auto const& section : parsed.sections) {
                if (Sc::applies(section.patterns, {}, address))
                    themes.emplace_back("theme “" + parsed.name + "” (id " + std::to_string(item->id) + ")", section.css);
            }
        }
    }
    with_page_inspector(arguments, app_name, [selector, properties, themes](PageInspector& inspector, Done done) { done(to_result(inspector.declared_style(selector, properties, themes))); }, std::move(done));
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
        if (address && (!parsed.error.empty() || !Sc::applies(parsed, *address)))
            continue;
        auto entry = Json::object();
        entry.set("id", Json::integer(item.id));
        entry.set("kind", Json::string(kind_word(item.kind)));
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
    result.set("kind", Json::string(kind_word(item->kind)));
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
    // NB: The person may have put a try of their own in its place since; that one stays.
    if (SiteCustomizationsModule::trial_owner() == &s_agent_trial_owner)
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
    if (person_is_trying()) {
        // NB: Whatever the agent was trying gave way to it, so there is nothing of the agent's left to end.
        m_trial.reset();
        done(ToolResult::error("The person is trying a theme or script of their own right now. Wait for them to finish."));
        return;
    }
    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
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
    if (!Sc::applies(parsed, address)) {
        done(ToolResult::error("This " + std::string(kind_word(kind)) + " does not apply to the tab's address, " + address + ". Check its " + (is_script ? "@match and @include lines." : "@-moz-document rules.")));
        return;
    }
    if (!is_script) {
        if (auto problem = why_ai_theme_is_refused(parsed)) {
            done(ToolResult::error(*problem));
            return;
        }
    }
    for (auto const& library : parsed.requires_) {
        if (!is_public_web_address(library)) {
            done(ToolResult::error("The library " + library + " is not an https address on the public internet (not this computer or its local network). Libraries are read only from there."));
            return;
        }
    }
    mark_driven(*target->tab, app_name);

    QPointer<Ladybird::Tab> tab = target->tab;
    auto alive = call_alive();
    auto start = [this, tab, is_script, parsed, address, done, alive](std::string composed) {
        // NB: Nothing starts for a call that was stopped while the page or the libraries were read.
        if (!alive())
            return;
        if (!tab || !is_tab_usable(*tab) || to_std(tab->url().serialize()) != address) {
            done(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
        end_trial();
        // NB: The person may have started a try of their own while the page or the libraries were read.
        if (person_is_trying()) {
            done(ToolResult::error("The person is trying a theme or script of their own right now. Wait for them to finish."));
            return;
        }
        auto entries = SiteCustomizationsModule::trial_entries(parsed, std::move(composed));
        // NB: A script is tried on the page that was checked for password fields and nowhere else: its address
        //     exactly, not every page its @match lines name.
        if (is_script) {
            auto without_fragment = address.substr(0, address.find('#'));
            for (auto& entry : entries)
                entry.includes = { { Sc::PatternKind::Url, without_fragment } };
        }
        SiteCustomizationsModule::set_trial(std::move(entries), {}, &s_agent_trial_owner);
        m_trial = Trial { tab, is_script };
        if (!m_trial_timer) {
            m_trial_timer = new QTimer(this);
            m_trial_timer->setSingleShot(true);
            connect(m_trial_timer, &QTimer::timeout, this, [this] { end_trial(); });
        }
        m_trial_timer->start(TRIAL_LIMIT_MS);
        if (is_script)
            tab->view().reload();
        if (is_script) {
            done(ToolResult::text("The script is running on the tab, which is reloading. Nothing is saved. Call end_try when you are done."));
            return;
        }
        // NB: A theme being tried shows on every tab it matches, such as the pages survey_site kept open.
        std::string others;
        for (auto const& [other, id] : m_tab_ids) {
            if (!other || other.data() == tab.data() || !is_tab_usable(*other) || !Sc::applies(parsed, to_std(other->url().serialize())))
                continue;
            others += (others.empty() ? "" : ", ") + std::to_string(id);
        }
        done(ToolResult::text(others.empty() ? "The theme is showing on the tab. Nothing is saved. Call end_try when you are done."
                                             : "The theme is showing on the tab, and on the other open tabs it matches: " + others + ". Look at each with screenshot. Nothing is saved. Call end_try when you are done."));
    };
    if (!is_script) {
        start({});
        return;
    }

    // A script is never run on a page that has a password field, since page script can read it.
    fetch_tree(*target->tab, [tab, parsed, done, start](std::optional<PageTree> page) {
        if (!page) {
            done(ToolResult::error(std::string(PAGE_DID_NOT_ANSWER)));
            return;
        }
        for (auto const& node : page->nodes()) {
            if (node.is_password) {
                done(ToolResult::error("This page has a password field. Scripts are not tried on pages with one."));
                return;
            }
        }
        gather_libraries(parsed.requires_, {}, [parsed, done, start](bool ok, Libraries libraries, std::string) {
            if (!ok) {
                // NB: Not why, which would tell an AI what a server it cannot reach answered.
                done(ToolResult::error("A library the script asks for could not be read."));
                return;
            }
            start(Sc::compose_script(parsed, library_sources(libraries)));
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
    if (auto problem = is_script ? why_ai_script_is_refused(parsed) : why_ai_theme_is_refused(parsed)) {
        done(ToolResult::error(*problem));
        return;
    }
    Libraries held;
    if (id) {
        auto const* item = Store::the().model().find(*id);
        if (!item || item->kind != kind) {
            done(ToolResult::error(std::string("There is no ") + kind_word(kind) + " with that id."));
            return;
        }
        // NB: A script the person made, or changed last, is theirs: an AI does not put its own code in it.
        if (is_script && !item->made_by.starts_with("ai:")) {
            done(ToolResult::error("The person made or last changed this script, so an AI does not replace it. Save a new script with another @name, or ask the person to change theirs."));
            return;
        }
        held = item->libraries;
    } else if (auto const* existing = Store::the().model().find_by_identity(kind, parsed.name, parsed.name_space)) {
        // NB: Saving a new file with the name of one the person keeps would replace it; that takes its id, on purpose.
        done(ToolResult::error(already_named_text(kind, parsed.name, existing->id)));
        return;
    }
    auto author = made_by(app_name);

    auto alive = call_alive();
    auto save = [parsed, source, id, kind, author, held, done, alive]() mutable {
        auto keep = [source, id, kind, author, name = parsed.name, name_space = parsed.name_space, done, alive](bool ok, Libraries libraries, std::string) {
            // NB: Nothing is kept for a call that was stopped while the libraries were read.
            if (!alive())
                return;
            if (!ok) {
                done(ToolResult::error("A library the script asks for could not be read, so nothing was saved."));
                return;
            }
            auto& store = Store::the();
            // NB: Checked again, as another save with this name may have finished while the person was asked or the
            //     libraries were read.
            if (!id) {
                if (auto const* existing = store.model().find_by_identity(kind, name, name_space)) {
                    done(ToolResult::error(already_named_text(kind, name, existing->id)));
                    return;
                }
            }
            auto outcome = id ? store.update(*id, source, author) : store.install(kind, source, author);
            if (!outcome.ok()) {
                done(ToolResult::error(outcome.error));
                return;
            }
            auto stored = store.set_libraries(outcome.id, std::move(libraries));
            auto warning = !outcome.warning.empty() ? outcome.warning : stored.warning;
            done(ToolResult::text("Saved " + std::string(kind_word(kind)) + " “" + name + "” with id " + std::to_string(outcome.id) + ". The person can switch it off or restore an earlier version in Themes and Scripts." + (warning.empty() ? "" : " Note: " + warning)));
        };
        gather_libraries(parsed.requires_, held, std::move(keep));
    };
    for (auto const& library : parsed.requires_) {
        // NB: A library the kept script already has is not read again, so it may stay wherever the person got it.
        auto is_held = std::any_of(held.begin(), held.end(), [&](auto const& entry) { return entry.first == library; });
        if (!is_held && !is_public_web_address(library)) {
            done(ToolResult::error("The library " + library + " is not an https address on the public internet (not this computer or its local network). New libraries are read only from there."));
            return;
        }
    }
    // NB: Saved without asking, like a theme: everything an AI keeps shows in Themes and Scripts, where the person can
    //     switch it off or restore an earlier version.
    save();
}

void AiService::set_customization_enabled(Json const& arguments, Done done)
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
    // NB: Only the person switches a script on: one that is off may be one they switched off.
    if (enabled && !item->enabled && item->kind == Sc::Kind::Script) {
        done(ToolResult::error("Only the person switches a script on, in Themes and Scripts. Tell them which one and why."));
        return;
    }
    // NB: A theme an AI switches on keeps to the rules of one it saves, so a theme the person switched off that loads
    //     from the network, or applies everywhere, stays off unless they switch it on themselves.
    if (enabled && !item->enabled) {
        auto parsed = Sc::parse(Sc::Kind::Theme, item->source);
        auto problem = parsed.error.empty() ? why_ai_theme_is_refused(parsed) : std::optional<std::string>(parsed.error);
        if (problem) {
            done(ToolResult::error("This theme can be switched on only by the person, in Themes and Scripts: " + *problem));
            return;
        }
    }
    Store::the().set_enabled(id, enabled);
    done(ToolResult::text(enabled ? "Switched on." : "Switched off."));
}

// MARK: Offering versions to compare


void AiService::add_offer_host(void const* key, int64_t process_group, std::function<bool(ThemeOffer)> show)
{
    std::erase_if(m_offer_hosts, [&](auto const& host) { return host.key == key && host.process_group == process_group; });
    m_offer_hosts.push_back({ key, process_group, std::move(show) });
}

void AiService::remove_offer_host(void const* key)
{
    std::erase_if(m_offer_hosts, [&](auto const& host) { return host.key == key; });
    bool previewed = false;
    std::erase_if(m_offers, [&](auto const& entry) {
        bool gone = entry.second.host == key;
        previewed = previewed || (gone && entry.first == m_previewing_offer);
        return gone;
    });
    if (previewed)
        preview_theme_option(m_previewing_offer, std::nullopt);
}

void AiService::preview_theme_option(uint64_t offer, std::optional<size_t> index)
{
    bool showing = SiteCustomizationsModule::trial_owner() == &s_offer_preview_owner;
    auto it = m_offers.find(offer);
    if (!index || it == m_offers.end() || *index >= it->second.sources.size()) {
        // NB: Only this offer's own preview: another pane may be showing one of its own.
        if (showing && offer == m_previewing_offer) {
            SiteCustomizationsModule::set_trial({});
            m_previewing_offer = 0;
        }
        return;
    }
    // NB: The person's own try, from Themes and Scripts, stays; the cards still save when clicked.
    if (person_is_trying())
        return;
    // NB: The agent's own try gives way to what the person points at, and a tried script is reloaded away.
    end_trial();
    auto parsed = Sc::parse(Sc::Kind::Theme, it->second.sources[*index]);
    if (!parsed.error.empty())
        return;
    Optional<int64_t> replacing;
    if (it->second.replacing)
        replacing = *it->second.replacing;
    SiteCustomizationsModule::set_trial(SiteCustomizationsModule::trial_entries(parsed, {}), replacing, &s_offer_preview_owner);
    m_previewing_offer = offer;
}

void AiService::drop_theme_offer(uint64_t offer)
{
    if (m_offers.erase(offer))
        preview_theme_option(offer, std::nullopt);
}

void AiService::pick_theme_option(uint64_t offer, size_t index, std::function<void(std::optional<std::string>)> done)
{
    auto it = m_offers.find(offer);
    if (it == m_offers.end() || index >= it->second.sources.size()) {
        done(std::nullopt);
        return;
    }
    auto pending = std::move(it->second);
    m_offers.erase(it);
    preview_theme_option(offer, std::nullopt);
    auto source = pending.sources[index];
    auto arguments = Json::object();
    arguments.set("source", Json::string(source));
    if (pending.replacing)
        arguments.set("id", Json::integer(*pending.replacing));
    auto replacing = pending.replacing;
    // NB: Saved as the agent would save it, by the same rules, and as its own.
    save_customization(false, arguments, pending.app_name, [source, index, replacing, done = std::move(done)](ToolResult result) {
        if (result.is_error) {
            done(theme_pick_message(index, false, std::nullopt));
            return;
        }
        auto parsed = Sc::parse(Sc::Kind::Theme, source);
        std::optional<int64_t> id = replacing;
        if (!id) {
            if (auto const* kept = Store::the().model().find_by_identity(Sc::Kind::Theme, parsed.name, parsed.name_space))
                id = kept->id;
        }
        done(theme_pick_message(index, true, id));
    });
}

void AiService::offer_theme_options(Json const& arguments, std::string const& app_name, Done done)
{
    if (auto problem = site_module_problem()) {
        done(ToolResult::error(*problem));
        return;
    }
    std::vector<std::string> sources;
    std::vector<std::string> given_labels;
    if (auto const* options = arguments.find("options")) {
        for (auto const& option : options->items())
            sources.push_back(option.as_string());
    }
    if (auto const* labels = arguments.find("labels")) {
        for (auto const& label : labels->items())
            given_labels.push_back(label.as_string());
    }
    if (auto problem = why_theme_options_are_refused(sources.size(), given_labels.size())) {
        done(ToolResult::error(*problem));
        return;
    }

    // The pane that runs this agent; an app outside Superbird has nowhere to show cards.
    OfferHost const* host = nullptr;
    auto lineage = lineage_of(m_current_client);
    for (auto const& candidate : m_offer_hosts) {
        if (std::find(lineage.begin(), lineage.end(), candidate.process_group) != lineage.end()) {
            host = &candidate;
            break;
        }
    }
    if (!host) {
        done(ToolResult::error("Theme options show only in Superbird's AI pane, and this app is not running in it. Try each version with try_theme, describe them, and let the person choose."));
        return;
    }

    auto target = resolve_tab(arguments, done);
    if (!target.has_value())
        return;
    auto address = to_std(target->tab->url().serialize());
    if (!is_web_address(address)) {
        done(ToolResult::error("Themes apply only to web pages (http and https), and this tab is not one."));
        return;
    }
    std::optional<int64_t> replacing;
    if (auto id = arguments.integer_at("id")) {
        auto const* item = Store::the().model().find(*id);
        if (!item || item->kind != Sc::Kind::Theme) {
            done(ToolResult::error("There is no theme with that id."));
            return;
        }
        replacing = *id;
    }

    ThemeOffer offer;
    offer.app_name = app_name;
    PendingOffer pending;
    pending.host = host->key;
    pending.app_name = app_name;
    pending.replacing = replacing;
    for (size_t i = 0; i < sources.size(); ++i) {
        auto which = "Option " + std::to_string(i + 1) + ": ";
        auto parsed = Sc::parse(Sc::Kind::Theme, sources[i]);
        if (!parsed.error.empty()) {
            done(ToolResult::error(which + parsed.error));
            return;
        }
        if (!Sc::applies(parsed, address)) {
            done(ToolResult::error(which + "it does not apply to the tab's address, " + address + ". Check its @-moz-document rules."));
            return;
        }
        if (auto problem = why_ai_theme_is_refused(parsed)) {
            done(ToolResult::error(which + *problem));
            return;
        }
        // NB: The options may share a @name, since only one is kept; a new one may not take the name of a kept one.
        if (!replacing) {
            if (auto const* existing = Store::the().model().find_by_identity(Sc::Kind::Theme, parsed.name, parsed.name_space)) {
                done(ToolResult::error(which + already_named_text(Sc::Kind::Theme, parsed.name, existing->id)));
                return;
            }
        }
        std::string css;
        for (auto const& section : parsed.sections)
            css += section.css;
        offer.options.push_back({ theme_option_label(i < given_labels.size() ? given_labels[i] : std::string(), parsed.name), parsed.description, theme_swatches(css) });
    }
    pending.sources = std::move(sources);
    mark_driven(*target->tab, app_name);

    offer.id = m_next_offer_id++;
    auto count = offer.options.size();
    auto id = offer.id;
    m_offers.emplace(id, std::move(pending));
    auto show = host->show;
    if (!show(std::move(offer))) {
        m_offers.erase(id);
        done(ToolResult::error("Superbird could not tell which conversation in the AI pane this came from, as more than one is working. Try each version with try_theme, describe them, and let the person choose."));
        return;
    }
    // NB: The agent's own try ends, so what the person points at is what the page shows.
    end_trial();
    done(ToolResult::text("The person sees " + std::to_string(count) + " options as cards in the AI pane. Pointing at one shows it on the page; nothing is saved until they click one. End your turn now and say in a sentence how the options differ. Their pick comes back as their next message: the option's number, counted from 1 in the order you gave, and the saved theme's id."));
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
        set_customization_enabled(arguments, std::move(done));
    else if (name == "offer_theme_options")
        offer_theme_options(arguments, app_name, std::move(done));
    else
        return false;
    return true;
}

#endif

}
