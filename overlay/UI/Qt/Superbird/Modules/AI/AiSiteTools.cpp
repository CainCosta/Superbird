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

#    include <QDialog>
#    include <QDialogButtonBox>
#    include <QFontDatabase>
#    include <QLabel>
#    include <QPlainTextEdit>
#    include <QPushButton>
#    include <QScreen>
#    include <QTimer>
#    include <QVBoxLayout>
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

#else

namespace Sc = Web::Superbird::SiteCustomization;
using namespace SiteCustomizations;

// How long a try stays on the page when nobody ends it.
static constexpr int TRIAL_LIMIT_MS = 10 * 60'000;
// How long the person has to answer the question about saving a script.
static constexpr int SAVE_QUESTION_TIMEOUT_MS = 60'000;
static constexpr int PROBE_TIMEOUT_MS = 8000;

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
    QPointer<Ladybird::Tab> tab = target->tab;
    auto asked_address = to_std(target->tab->url().serialize());
    auto promise = target->tab->view().request_reader_document();
    promise->when_resolved([this, tab, asked_address, use, finish_once](String& html) {
        // NB: The page may have gone somewhere else, or out of reach, while it was read.
        if (!tab || !is_tab_usable(*tab) || to_std(tab->url().serialize()) != asked_address) {
            finish_once(ToolResult::error(std::string(TAB_NOT_AVAILABLE)));
            return;
        }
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
        auto entries = SiteCustomizationsModule::trial_entries(parsed, std::move(composed));
        // NB: A script is tried on the page that was checked for password fields and nowhere else: its address
        //     exactly, not every page its @match lines name.
        if (is_script) {
            auto without_fragment = address.substr(0, address.find('#'));
            for (auto& entry : entries)
                entry.includes = { { Sc::PatternKind::Url, without_fragment } };
        }
        SiteCustomizationsModule::set_trial(std::move(entries));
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
        gather_libraries(parsed.requires_, {}, [parsed, done, start](bool ok, Libraries libraries, std::string) {
            if (!ok) {
                // NB: Not why, which would tell an AI what a server it cannot reach answered.
                done(ToolResult::error("A library the script asks for could not be read."));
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

// Asks the person, in the window they are using, before an AI keeps or switches on a script. It shows the sites, the
// libraries and the whole file, which scrolls. The AI is answered as soon as the person answers, and told no if they do
// not answer in time, when the question closes.
void AiService::ask_about_script(std::string const& app_name, std::string const& question, Sc::Parsed const& parsed, std::string const& source, std::string const& accept_text, std::function<void()> go, Done done)
{
    auto* window = front_window();
    if (!window) {
        done(ToolResult::error("There is no normal window open to ask the person in."));
        return;
    }
    std::string sites;
    for (auto const& site : sites_of(parsed))
        sites += (sites.empty() ? "" : ", ") + site;

    auto* dialog = new QDialog(window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QString("Let %1 use a script?").arg(QString::fromStdString(app_name)));
    auto* layout = new QVBoxLayout(dialog);
    auto add_text = [&](QString const& text, bool bold = false) {
        auto* label = new QLabel(text);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        if (bold) {
            auto font = label->font();
            font.setBold(true);
            label->setFont(font);
        }
        layout->addWidget(label);
    };
    add_text(QString("%1 wants to %2 “%3”.").arg(QString::fromStdString(app_name), QString::fromStdString(question), QString::fromStdString(parsed.name)), true);
    add_text(QString("It runs in the page, with the page's access, on: %1.").arg(QString::fromStdString(sites)));
    if (!parsed.requires_.empty()) {
        std::string libraries;
        for (auto const& library : parsed.requires_)
            libraries += "\n" + library;
        add_text(QString("It also loads code from:%1").arg(QString::fromStdString(libraries)));
    }
    add_text("The whole file:");
    // NB: The whole file, not an excerpt: what it does may be at its very end.
    auto* code = new QPlainTextEdit(QString::fromStdString(source));
    code->setReadOnly(true);
    code->setLineWrapMode(QPlainTextEdit::NoWrap);
    code->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    layout->addWidget(code, 1);
    add_text("You can switch it off or restore an earlier version in Themes and Scripts.");
    auto* buttons = new QDialogButtonBox;
    buttons->addButton(QDialogButtonBox::Cancel);
    auto* accept = buttons->addButton(QString::fromStdString(accept_text), QDialogButtonBox::AcceptRole);
    // NB: Cancel is the default, so Return does not run code the person has not read.
    buttons->button(QDialogButtonBox::Cancel)->setDefault(true);
    accept->setAutoDefault(false);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    layout->addWidget(buttons);

    // Fits the screen it is on, the smallest laptop screens included.
    auto available = (window->screen() ? window->screen()->availableGeometry() : QRect(0, 0, 1024, 768));
    dialog->resize(std::min(720, available.width() - 40), std::min(640, available.height() - 60));

    auto settled = std::make_shared<bool>(false);
    auto alive = call_alive();
    QObject::connect(dialog, &QDialog::finished, this, [settled, alive, go = std::move(go), done](int result) {
        if (*settled)
            return;
        *settled = true;
        // NB: Stop, or the app going away, ends the call; an answer after that does nothing.
        if (!alive())
            return;
        if (result == QDialog::Accepted)
            go();
        else
            done(ToolResult::error("The person did not allow it, so nothing was saved. Do not ask again unless they ask you to."));
    });
    // NB: A window that closes takes its question with it, without an answer, so the AI is told here.
    QObject::connect(dialog, &QObject::destroyed, this, [settled, alive, done] {
        if (*settled)
            return;
        *settled = true;
        if (!alive())
            return;
        done(ToolResult::error("The window the question was in closed before the person answered, so nothing was saved."));
    });
    QPointer<QDialog> question_dialog = dialog;
    QTimer::singleShot(SAVE_QUESTION_TIMEOUT_MS, this, [question_dialog] {
        // NB: Closed, so a Save pressed later cannot look as though it did something.
        if (question_dialog)
            question_dialog->reject();
    });
    // The question closes, unanswered, when the call ends some other way (Stop, the app going away).
    auto watch = std::make_shared<std::function<void()>>();
    *watch = [this, question_dialog, alive, weak_watch = std::weak_ptr(watch)] {
        if (!question_dialog)
            return;
        if (!alive()) {
            question_dialog->reject();
            return;
        }
        if (auto watch = weak_watch.lock())
            QTimer::singleShot(500, this, [watch] { (*watch)(); });
    };
    (*watch)();
    dialog->show();
    dialog->raise();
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
    if (!is_script) {
        if (auto problem = why_ai_theme_is_refused(parsed)) {
            done(ToolResult::error(*problem));
            return;
        }
    }
    Libraries held;
    if (id) {
        auto const* item = Store::the().model().find(*id);
        if (!item || item->kind != kind) {
            done(ToolResult::error(std::string("There is no ") + (is_script ? "script" : "theme") + " with that id."));
            return;
        }
        held = item->libraries;
    } else if (auto const* existing = Store::the().model().find_by_identity(kind, parsed.name, parsed.name_space)) {
        // NB: Saving a new file with the name of one the person keeps would replace it; that takes its id, on purpose.
        done(ToolResult::error(std::string("There is already a ") + (is_script ? "script" : "theme") + " named “" + parsed.name + "” with id " + std::to_string(existing->id) + ". Pass its id to change it, or give the new one another @name."));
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
                    done(ToolResult::error(std::string("There is already a ") + (kind == Sc::Kind::Script ? "script" : "theme") + " named “" + name + "” with id " + std::to_string(existing->id) + ". Pass its id to change it, or give the new one another @name."));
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
            done(ToolResult::text("Saved " + std::string(kind == Sc::Kind::Theme ? "theme" : "script") + " “" + name + "” with id " + std::to_string(outcome.id) + ". The person can switch it off or restore an earlier version in Themes and Scripts." + (warning.empty() ? "" : " Note: " + warning)));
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
    auto shown_source = item->source;
    auto apply = [id, enabled, done, shown_source] {
        // NB: The person allowed the file they were shown; if it changed meanwhile, nothing is switched on.
        auto const* now = Store::the().model().find(id);
        if (!now || (enabled && now->source != shown_source)) {
            done(ToolResult::error("The script changed while the person was asked, so it was not switched on."));
            return;
        }
        Store::the().set_enabled(id, enabled);
        done(ToolResult::text(enabled ? "Switched on." : "Switched off."));
    };
    // NB: A theme an AI switches on keeps to the rules of one it saves, so a theme the person switched off that loads
    //     from the network, or applies everywhere, stays off unless they switch it on themselves.
    if (enabled && item->kind == Sc::Kind::Theme && !item->enabled) {
        auto parsed = Sc::parse(Sc::Kind::Theme, item->source);
        auto problem = parsed.error.empty() ? why_ai_theme_is_refused(parsed) : std::optional<std::string>(parsed.error);
        if (problem) {
            done(ToolResult::error("This theme can be switched on only by the person, in Themes and Scripts: " + *problem));
            return;
        }
    }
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
