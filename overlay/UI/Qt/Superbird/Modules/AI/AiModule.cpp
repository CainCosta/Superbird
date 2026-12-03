/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibURL/Parser.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Core/ActiveWindowModule.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/StdString.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/AI/AcpPane.h>
#include <UI/Qt/Superbird/Modules/AI/AiModule.h>
#include <UI/Qt/Superbird/Modules/AI/AiService.h>
#include <UI/Qt/Superbird/Modules/AI/AiText.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiFolder.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteChats.h>
#if defined(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsList.h>
#    include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#endif
#include <UI/Qt/Tab.h>
#include <UI/Qt/TabBar.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WindowToolbar.h>

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QCoreApplication>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QMessageBox>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSaveFile>
#include <QTimer>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <map>

namespace Superbird {

static constexpr StringView CONNECTIONS_ACTION_ID = "ai.connections"sv;
static constexpr StringView PANE_ACTION_ID = "ai.pane"sv;

static constexpr StringView FOLDER_OPTION_ID = "folder"sv;
static constexpr StringView RUN_FREELY_OPTION_ID = "agents_run_freely"sv;
static constexpr StringView SHOW_TOOL_CALLS_OPTION_ID = "show_tool_calls"sv;
static constexpr StringView OPEN_FOLDER_BUTTON_ID = "open_folder"sv;
static constexpr StringView CHANGE_FOLDER_BUTTON_ID = "change_folder"sv;
static constexpr StringView CLAUDE_MODEL_OPTION_ID = "claude_model"sv;
static constexpr StringView CLAUDE_EFFORT_OPTION_ID = "claude_effort"sv;
static constexpr StringView CODEX_MODEL_OPTION_ID = "codex_model"sv;
static constexpr StringView CODEX_EFFORT_OPTION_ID = "codex_effort"sv;

// NB: "default" leaves the choice to the agent: its own default, or what the person set in its own settings.
static constexpr StringView AGENT_DEFAULT_CHOICE = "default"sv;
static constexpr Array<ModuleChoice, 5> CLAUDE_MODEL_CHOICES { {
    { "claude-sonnet-5-5"sv, "Sonnet 5.5"sv },
    { "claude-opus-5-5"sv, "Opus 5.5"sv },
    { "claude-fable-5-2"sv, "Fable 5.2"sv },
    { "claude-haiku-5-5"sv, "Haiku 5.5"sv },
    { AGENT_DEFAULT_CHOICE, "Claude Code's default"sv },
} };
static constexpr Array<ModuleChoice, 6> CLAUDE_EFFORT_CHOICES { {
    { "low"sv, "Low"sv },
    { "medium"sv, "Medium"sv },
    { "high"sv, "High"sv },
    { "xhigh"sv, "Extra high"sv },
    { "max"sv, "Max"sv },
    { AGENT_DEFAULT_CHOICE, "The model's default"sv },
} };
static constexpr Array<ModuleChoice, 3> CODEX_MODEL_CHOICES { {
    { "gpt-6.2-sol"sv, "GPT-6.2 Sol"sv },
    { "gpt-6.2-astra"sv, "GPT-6.2 Astra"sv },
    { AGENT_DEFAULT_CHOICE, "Codex's default"sv },
} };
static constexpr Array<ModuleChoice, 7> CODEX_EFFORT_CHOICES { {
    { "low"sv, "Low"sv },
    { "medium"sv, "Medium"sv },
    { "high"sv, "High"sv },
    { "xhigh"sv, "Extra high"sv },
    { "max"sv, "Max"sv },
    { "ultra"sv, "Ultra"sv },
    { AGENT_DEFAULT_CHOICE, "The model's default"sv },
} };

static std::string const& default_folder()
{
    static std::string const folder = [] {
#if defined(Q_OS_MACOS)
        auto platform = Ai::FolderPlatform::MacOS;
#else
        auto platform = Ai::FolderPlatform::Xdg;
#endif
        return Ai::default_ai_folder(platform, QDir::homePath().toStdString(), qEnvironmentVariable("XDG_DATA_HOME").toStdString());
    }();
    return folder;
}

static constexpr Array<ModuleButton, 2> FOLDER_BUTTONS { {
    { OPEN_FOLDER_BUTTON_ID, "Open AI folder"sv },
    { CHANGE_FOLDER_BUTTON_ID, "Change folder\u2026"sv },
} };

static constexpr Array<ModuleOption, 7> OPTIONS { {
    {
        .id = FOLDER_OPTION_ID,
        .label = "AI folder"sv,
        .description = "Where the agents in the AI pane work and keep what they make. Superbird puts its instructions for them (SUPERBIRD.md) in the usual place, or in a folder that is new or empty; it leaves any other folder as it is. Leave empty for the usual place for app data."sv,
        .kind = ModuleOption::Kind::Text,
        .default_value = ""sv,
        .placeholder = [] { return StringView { default_folder().data(), default_folder().size() }; },
        .buttons = FOLDER_BUTTONS.span(),
    },
    {
        .id = RUN_FREELY_OPTION_ID,
        .label = "Agents run commands without asking"sv,
        .description = "Off: an agent in the AI pane asks you before it runs a command, or changes files outside the AI folder. What it does in your tabs, and with the files in the AI folder, never asks. On: it never asks."sv,
        .kind = ModuleOption::Kind::Switch,
        .default_value = "true"sv,
    },
    {
        .id = SHOW_TOOL_CALLS_OPTION_ID,
        .label = "Show tool calls"sv,
        .description = "Show the browser tools an agent in the AI pane uses as it works, such as \"superbird: computed_style\", and the ones that fail. Off: you see only what the agent says."sv,
        .kind = ModuleOption::Kind::Switch,
        .default_value = "false"sv,
    },
    {
        .id = CLAUDE_MODEL_OPTION_ID,
        .label = "Claude Code model"sv,
        .description = "The model Claude Code uses in the AI pane. A model your Claude plan does not include leaves Claude Code on its own default."sv,
        .kind = ModuleOption::Kind::Choice,
        .default_value = "claude-sonnet-5-5"sv,
        .choices = CLAUDE_MODEL_CHOICES.span(),
    },
    {
        .id = CLAUDE_EFFORT_OPTION_ID,
        .label = "Claude Code thinking"sv,
        .description = "How hard Claude Code thinks before it answers. Higher is slower and uses more of your plan."sv,
        .kind = ModuleOption::Kind::Choice,
        .default_value = "medium"sv,
        .choices = CLAUDE_EFFORT_CHOICES.span(),
    },
    {
        .id = CODEX_MODEL_OPTION_ID,
        .label = "Codex model"sv,
        .description = "The model Codex uses in the AI pane. A model your ChatGPT plan does not include leaves Codex on its own default."sv,
        .kind = ModuleOption::Kind::Choice,
        .default_value = "gpt-6.2-sol"sv,
        .choices = CODEX_MODEL_CHOICES.span(),
    },
    {
        .id = CODEX_EFFORT_OPTION_ID,
        .label = "Codex thinking"sv,
        .description = "How hard Codex reasons before it answers. Higher is slower and uses more of your plan."sv,
        .kind = ModuleOption::Kind::Choice,
        .default_value = "medium"sv,
        .choices = CODEX_EFFORT_CHOICES.span(),
    },
} };

static constexpr Array<ModuleShortcut, 1> SHORTCUTS { {
    { .command_id = PANE_ACTION_ID, .title = "Show or hide the AI pane"sv, .default_shortcut = "Ctrl+Alt+I"sv },
} };

ModuleInfo AiModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "AI"sv,
        .description = "Let apps such as Claude Desktop, and Claude Code and Codex in a pane beside the page, read your tabs and click, type and open tabs for you. Off until you turn it on. Apps connect without asking; private windows, built-in pages and password fields stay out of reach."sv,
        .enabled_by_default = false,
        .options = OPTIONS.span(),
        .shortcuts = SHORTCUTS.span(),
    };
}

static constexpr int PANE_WIDTH = 380;

// A brain, drawn on a 16-point grid: three lobes a side, the line between the halves and a fold in each lobe pair.
static QIcon create_brain_icon(QColor color, int size)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pixmap(size * scale, size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.scale(size / 16.0, size / 16.0);
        painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(Qt::NoBrush);

        struct Lobe {
            qreal x;
            qreal y;
            qreal radius;
        };
        static constexpr Array<Lobe, 6> lobes { {
            { 5.6, 4.6, 2.6 },
            { 3.9, 8.2, 2.5 },
            { 5.4, 11.6, 2.6 },
            { 10.4, 4.6, 2.6 },
            { 12.1, 8.2, 2.5 },
            { 10.6, 11.6, 2.6 },
        } };
        QPainterPath outline;
        outline.addRect(5.0, 3.6, 6.0, 8.0);
        for (auto const& lobe : lobes) {
            QPainterPath circle;
            circle.addEllipse(QPointF(lobe.x, lobe.y), lobe.radius, lobe.radius);
            outline = outline.united(circle);
        }
        painter.drawPath(outline);

        QPainterPath folds;
        folds.moveTo(8.0, 3.6);
        folds.lineTo(8.0, 11.6);
        folds.moveTo(8.0, 6.4);
        folds.cubicTo(6.8, 6.4, 6.0, 5.7, 5.9, 4.6);
        folds.moveTo(8.0, 6.4);
        folds.cubicTo(9.2, 6.4, 10.0, 5.7, 10.1, 4.6);
        folds.moveTo(3.9, 9.8);
        folds.cubicTo(5.2, 9.8, 6.1, 9.2, 6.3, 8.0);
        folds.moveTo(12.1, 9.8);
        folds.cubicTo(10.8, 9.8, 9.9, 9.2, 9.7, 8.0);
        painter.drawPath(folds);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

// Whether a button in Settings was pressed since the last look: about:settings stores a new value under its id at each
// press. NB: Once for the app, not per window, as every window's module hears of the change. The first look only learns
// the value, so a press stored before the browser started does nothing.
static bool take_button_press(StringView button_id)
{
    static std::map<std::string, std::string, std::less<>> seen;
    auto stored = WindowHost::stored_module_option(AiModule::MODULE_ID, button_id);
    auto value = stored.has_value() ? Ai::to_std(*stored) : std::string();
    auto [entry, is_new] = seen.try_emplace(std::string(button_id.characters_without_null_termination(), button_id.length()), value);
    // NB: A value that went away, as when settings are replaced, is no press.
    if (is_new || entry->second == value || value.empty()) {
        entry->second = std::move(value);
        return false;
    }
    entry->second = std::move(value);
    return true;
}

AiModule::AiModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    AiService::the().add_window(*this);
    update_pane_button();
    take_button_press(OPEN_FOLDER_BUTTON_ID);
    take_button_press(CHANGE_FOLDER_BUTTON_ID);
}

AiModule::~AiModule()
{
#if defined(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
    // NB: Themes and Scripts was made first, so it is still here, and must not call back into a module that is gone.
    if (m_site_customizations)
        m_site_customizations->on_running_changed = nullptr;
#endif
    remove_pane();
    // NB: The button goes first, so that it never shows an action that is gone. Both go right away: a deferred delete
    //     from a settings change would wait for an event loop level that never comes.
    delete m_pane_button.data();
    delete m_pane_action.data();
    AiService::the().remove_window(*this);
}

void AiModule::on_enabled_changed(bool enabled)
{
    follow_site_customizations();
    // The pane's agents end with it.
    if (!enabled)
        remove_pane();
    update_pane_button();
    AiService::the().refresh();
}

void AiModule::on_settings_changed()
{
    // NB: Later, as the folder picker runs its own event loop, which must not be inside a settings change.
    if (take_button_press(OPEN_FOLDER_BUTTON_ID))
        QTimer::singleShot(0, [] { open_ai_folder(); });
    if (take_button_press(CHANGE_FOLDER_BUTTON_ID))
        QTimer::singleShot(0, [] { choose_ai_folder(); });
    follow_site_customizations();
    // NB: The tooltip names the shortcut, which can be changed in the settings.
    update_pane_button();
    if (m_pane)
        static_cast<AcpPane*>(m_pane.data())->settings_changed();
}

std::string AiModule::ai_folder()
{
    auto chosen = WindowHost::module_option(MODULE_ID, FOLDER_OPTION_ID);
    return Ai::resolve_ai_folder(Ai::to_std(chosen), QDir::homePath().toStdString(), default_folder());
}

std::optional<AiModule::PreparedFolder> AiModule::prepare_ai_folder(std::string& problem)
{
    auto folder = ai_folder();
    auto path = QString::fromStdString(folder);
    QDir dir(path);
    // NB: Superbird's instructions go only into a folder that is Superbird's: the usual one, one it makes now, one that
    //     is empty, or one that has them already. A folder of the person's own (their home, a project) is left as it
    //     is, as agents in its folders would read them too.
    bool is_superbirds = folder == default_folder() || !dir.exists() || dir.isEmpty(QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    if (!QDir().mkpath(path)) {
        problem = "Superbird could not make the AI folder " + folder + ". Pick another in Settings, Superbird, AI.";
        return {};
    }
    // NB: Never the root, the home folder or a folder that holds it, by where the folder really is (a link can lead
    //     there): agents use the AI folder's files without asking.
    auto real = QDir(path).canonicalPath();
    auto home = QDir(QDir::homePath()).canonicalPath();
    if (real.isEmpty() || real == "/" || real.compare(home, Qt::CaseInsensitive) == 0 || home.startsWith(real + "/", Qt::CaseInsensitive)) {
        problem = "The AI folder " + folder + " is, or holds, your home folder. Pick another in Settings, Superbird, AI.";
        return {};
    }
    auto read_entry = [&](std::string_view name) {
        struct Entry {
            QString path;
            std::string_view name;
            std::optional<std::string> existing;
            bool readable { true };
        };
        Entry entry { dir.filePath(QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()))), name, {}, true };
        if (QFile file(entry.path); file.exists()) {
            // NB: A file that cannot be read is left alone, like one the person wrote.
            entry.readable = file.open(QIODevice::ReadOnly);
            if (entry.readable)
                entry.existing = file.readAll().toStdString();
        }
        if (entry.existing && Ai::is_written_by_superbird(*entry.existing))
            is_superbirds = true;
        return entry;
    };

    auto primary = read_entry(Ai::instruction_file_name());
    std::vector<decltype(primary)> legacy_files;
    for (auto name : Ai::legacy_instruction_file_names())
        legacy_files.push_back(read_entry(name));

    bool has_instructions = primary.existing.has_value();
    if (is_superbirds && primary.readable && Ai::should_write_instructions(primary.existing)) {
        QSaveFile file(primary.path);
        auto const& text = Ai::agent_instructions();
        if (!file.open(QIODevice::WriteOnly) || file.write(text.data(), static_cast<qint64>(text.size())) < 0 || !file.commit())
            dbgln("AI: could not write {} in the AI folder", StringView { primary.name.data(), primary.name.size() });
        else
            has_instructions = true;
    }
    // NB: Clean up legacy Superbird-managed AGENTS.md / CLAUDE.md files once SUPERBIRD.md is in place, leaving any
    //     version the person edited untouched.
    if (is_superbirds && has_instructions) {
        for (auto const& legacy : legacy_files) {
            if (legacy.existing && Ai::is_written_by_superbird(*legacy.existing))
                QFile::remove(legacy.path);
        }
    }
    return PreparedFolder { folder, has_instructions };
}

bool AiModule::agents_run_freely()
{
    return WindowHost::module_option_is_on(MODULE_ID, RUN_FREELY_OPTION_ID);
}

std::vector<Ai::AcpConfigValue> AiModule::agent_config_values(Ai::AcpAgent const& agent)
{
    StringView model_option;
    StringView effort_option;
    if (agent.id == std::string_view("claude-code")) {
        model_option = CLAUDE_MODEL_OPTION_ID;
        effort_option = CLAUDE_EFFORT_OPTION_ID;
    } else if (agent.id == std::string_view("codex")) {
        model_option = CODEX_MODEL_OPTION_ID;
        effort_option = CODEX_EFFORT_OPTION_ID;
    } else {
        return {};
    }
    std::vector<Ai::AcpConfigValue> values;
    // NB: The model goes first: it decides which efforts the agent offers.
    auto add = [&](std::string_view config_id, StringView option_id) {
        auto value = Ai::to_std(WindowHost::module_option(MODULE_ID, option_id));
        if (!config_id.empty() && !value.empty() && StringView { value.data(), value.size() } != AGENT_DEFAULT_CHOICE)
            values.push_back({ std::string(config_id), std::move(value) });
    };
    add(agent.model_config_id, model_option);
    add(agent.effort_config_id, effort_option);
    return values;
}

void AiModule::open_ai_folder()
{
    std::string problem;
    if (auto prepared = prepare_ai_folder(problem)) {
        if (QDesktopServices::openUrl(QUrl::fromLocalFile(QString::fromStdString(prepared->path))))
            return;
        problem = "Superbird could not show the AI folder " + prepared->path + " in the file manager.";
    }
    QMessageBox::warning(QApplication::activeWindow(), "AI folder", QString::fromStdString(problem));
}

void AiModule::choose_ai_folder()
{
    auto chosen = QFileDialog::getExistingDirectory(QApplication::activeWindow(), "AI folder", QString::fromStdString(ai_folder()));
    if (chosen.isEmpty())
        return;
    // NB: Agents use the AI folder's files without asking, so the root, the home folder or a folder that holds it is
    //     refused here, where the person can pick again, rather than quietly swapped for the usual place later.
    auto real = QDir(chosen).canonicalPath();
    auto home = QDir(QDir::homePath()).canonicalPath();
    if (real.isEmpty() || real == "/" || real.compare(home, Qt::CaseInsensitive) == 0 || home.startsWith(real + "/", Qt::CaseInsensitive)) {
        QMessageBox::warning(QApplication::activeWindow(), "AI folder", "Agents use the AI folder's files without asking, so it cannot be your home folder, a folder that holds it, or the whole disk. Pick another folder.");
        return;
    }
    // NB: Every window's pane follows the setting through on_settings_changed(), and about:settings shows it.
    set_ai_folder(chosen.toStdString());
}

bool AiModule::shows_tool_calls()
{
    return WindowHost::module_option_is_on(MODULE_ID, SHOW_TOOL_CALLS_OPTION_ID);
}

void AiModule::set_ai_folder(std::string const& folder)
{
    // NB: The usual place is kept as an empty setting, so it follows the person's home if that moves.
    auto value = folder == default_folder() ? std::string() : folder;
    Ladybird::Application::settings().set_superbird_module_option(MUST(String::from_utf8(MODULE_ID)), MUST(String::from_utf8(FOLDER_OPTION_ID)), MUST(String::from_utf8(StringView(value.data(), value.size()))));
}

void AiModule::on_pending_opener(Ladybird::Tab* opener)
{
    m_pending_opener = opener;
    m_person_tab = m_window.current_tab();
}

void AiModule::on_tab_added(Ladybird::Tab& tab)
{
    auto opener = m_pending_opener;
    auto person_tab = m_person_tab;
    m_pending_opener = nullptr;
    m_person_tab = nullptr;
    if (opener && opener != &tab && ModuleRegistry::the().is_enabled(MODULE_ID))
        AiService::the().note_opener(tab, *opener, person_tab);
}

void AiModule::on_active_tab_changed(Ladybird::Tab*)
{
    // NB: Themes and Scripts tells of the new tab itself once followed; this covers the first tab, which comes before.
    follow_site_customizations();
    update_pane_look();
    follow_current_site();
}

// The site a tab is on, as the AI pane keeps conversations: its registrable domain (outlook.com for outlook.live.com),
// its host when it has none (localhost), or Superbird's own pages for every page that is not on the web.
static std::string site_of_tab(Ladybird::Tab* tab)
{
    if (!tab || !tab->is_loaded())
        return std::string(Ai::BROWSER_SITE);
    auto url = tab->url();
    if ((url.scheme() != "http"sv && url.scheme() != "https"sv) || !url.host().has_value())
        return std::string(Ai::BROWSER_SITE);
    std::string site;
    if (auto domain = url.host()->registrable_domain(); domain.has_value())
        site = to_std_string(*domain);
    else
        site = to_std_string(url.serialized_host());
    std::transform(site.begin(), site.end(), site.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
    if (Ai::site_notes_path(site).empty())
        return std::string(Ai::BROWSER_SITE);
    return site;
}

void AiModule::follow_current_site()
{
    auto* tab = m_window.current_tab();
    if (tab != m_site_tab.data()) {
        QObject::disconnect(m_site_title_connection);
        QObject::disconnect(m_site_loading_connection);
        QObject::disconnect(m_site_icon_connection);
        m_site_tab = tab;
        // NB: A tab that goes to another site changes its title and its icon, and starts and ends loading.
        if (tab) {
            m_site_title_connection = QObject::connect(tab, &Ladybird::Tab::title_changed, &m_window, [this](int, QString const&) { update_pane_site(); });
            m_site_loading_connection = QObject::connect(tab, &Ladybird::Tab::loading_changed, &m_window, [this] { update_pane_site(); });
            m_site_icon_connection = QObject::connect(tab, &Ladybird::Tab::favicon_changed, &m_window, [this](int, QIcon const&) { update_pane_site(); });
        }
    }
    update_pane_site();
}

void AiModule::update_pane_site()
{
    auto* pane = static_cast<AcpPane*>(m_pane.data());
    if (!pane)
        return;
    auto* tab = m_window.current_tab();
    pane->set_site(site_of_tab(tab));
    // NB: Also for the same site, as its icon comes in after the page does.
    pane->site_icon_changed();
    pane->set_page(tab ? to_std_string(tab->url().to_byte_string()) : std::string {});
}

void AiModule::follow_site_customizations()
{
    if (m_follows_site_customizations)
        return;
    m_follows_site_customizations = true;
#if defined(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
    m_site_customizations = static_cast<SiteCustomizationsModule*>(m_window.superbird().module(SiteCustomizationsModule::MODULE_ID));
    if (m_site_customizations)
        m_site_customizations->on_running_changed = [this] { update_pane_look(); };
#endif
}

void AiModule::update_pane_look()
{
    if (!m_pane_action)
        return;
    QString running;
#if defined(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
    if (m_site_customizations) {
        auto counts = m_site_customizations->running_on_current_page();
        running = describe_running(counts.themes, counts.scripts);
    }
#endif
    // NB: The icon only, so a checked button (the pane open) keeps its checked look and still shows the color.
    auto color = running.isEmpty() ? Ladybird::Theme::chrome(m_window).icon : Ladybird::Theme::accent();
    m_pane_action->setIcon(create_brain_icon(color, Ladybird::TOOLBAR_ICON_SIZE));

    auto tip = running.isEmpty() ? QStringLiteral("Show or hide the AI pane") : QString("AI · %1 running here").arg(running);
    if (auto shortcut = WindowHost::shortcut_text(PANE_ACTION_ID); !shortcut.isEmpty())
        tip += QString("  %1").arg(shortcut);
    m_pane_action->setToolTip(tip);
}

void AiModule::on_chrome_style_changed()
{
    update_pane_look();
    // NB: The pane takes the appearance, color theme and contrast of the chrome, as the toolbar does.
    if (m_pane)
        static_cast<AcpPane*>(m_pane.data())->restyle();
}

bool AiModule::can_show_pane() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID) && m_window.is_private() == WebView::IsPrivate::No;
}

bool AiModule::pane_is_shown() const
{
    // NB: A pane held back while a page is full screen is still open; it comes back as the page leaves full screen.
    return m_pane && (!m_pane->isHidden() || m_window.tab_widget().page_side_pane_is_held_back());
}

void AiModule::update_pane_button()
{
    auto wanted = can_show_pane();
    if (!m_pane_action) {
        // NB: The button is made with the window and stays for its life, only hiding, so that turning AI off and on
        //     again keeps its place among the other module buttons.
        m_pane_action = new QAction("AI", &m_window);
        m_pane_action->setCheckable(true);
        QObject::connect(m_pane_action, &QAction::triggered, &m_window, [this] {
            toggle_pane();
        });
        on_chrome_style_changed();
        m_pane_action->setVisible(wanted);
        m_pane_button = &m_window.toolbar().add_module_button(*m_pane_action);
    }
    update_pane_look();
    m_pane_action->setChecked(pane_is_shown());
    m_pane_action->setVisible(wanted);
    if (m_pane_button)
        m_pane_button->setVisible(wanted);
}

// Hides or removes the pane, and gives the page the focus back rather than leaving it in a pane that goes.
template<typename Callback>
static void put_pane_away(Ladybird::BrowserWindow& window, QWidget& pane, Callback hide_or_remove)
{
    auto pane_had_focus = pane.isAncestorOf(QApplication::focusWidget());
    hide_or_remove();
    if (auto* tab = window.current_tab(); tab && pane_had_focus)
        tab->view().setFocus(Qt::OtherFocusReason);
}

void AiModule::remove_pane()
{
    if (!m_pane)
        return;
    put_pane_away(m_window, *m_pane, [this] {
        m_window.tab_widget().set_page_side_pane(nullptr, 0);
        delete m_pane.data();
    });
}

void AiModule::toggle_pane()
{
    // NB: Hiding keeps the pane, its conversation and its agent; only turning AI off or closing the window ends them.
    // NB: A page that is full screen keeps all of the window; the pane waits for it to leave full screen.
    if (m_window.tab_widget().is_page_full_screen())
        return;
    if (m_pane) {
        if (!m_pane->isHidden()) {
            put_pane_away(m_window, *m_pane, [this] { m_pane->hide(); });
        } else if (can_show_pane()) {
            m_pane->show();
            static_cast<AcpPane*>(m_pane.data())->focus_input();
        }
        update_pane_button();
        return;
    }
    if (!can_show_pane()) {
        update_pane_button();
        return;
    }
    AcpPane::Window hooks;
    hooks.site_icon = [this](std::string const& site) -> QIcon {
        // NB: The current tab first, the one the person sees and whose icon the themes and scripts above show too; the
        //     first tab of the site could be another one, still showing the icon of the site it came from.
        if (auto* current = m_window.current_tab(); current && site_of_tab(current) == site)
            return current->favicon();
        QIcon icon;
        m_window.for_each_tab([&](Ladybird::Tab& tab) {
            if (icon.isNull() && site_of_tab(&tab) == site)
                icon = tab.favicon();
        });
        return icon;
    };
    hooks.go_to_site = [this](std::string const& site) {
        for (int index = 0; index < m_window.tab_count(); ++index) {
            if (site_of_tab(m_window.tab_at(index)) == site) {
                m_window.activate_tab(index);
                return true;
            }
        }
        // NB: With no tab of the site left, the site opens in a new one.
        if (site == Ai::BROWSER_SITE)
            return false;
        auto url = URL::Parser::basic_parse(MUST(String::formatted("https://{}/", StringView { site.data(), site.size() })));
        if (!url.has_value())
            return false;
        m_window.new_tab_from_url(*url, Web::HTML::ActivateTab::Yes, Ladybird::BrowserWindow::TabLocation::after_current_tab());
        return true;
    };
    hooks.marked_site_changed = [this] { m_window.superbird().tab_markers_changed(); };
    hooks.open_url = [this](QUrl const& link) {
        auto url = URL::Parser::basic_parse(ak_string_from_qstring(link.toString(QUrl::FullyEncoded)));
        if (url.has_value())
            m_window.new_tab_from_url(*url, Web::HTML::ActivateTab::Yes, Ladybird::BrowserWindow::TabLocation::after_current_tab());
    };
    auto* pane = new AcpPane(std::move(hooks));
    m_pane = pane;
    pane->set_site(site_of_tab(m_window.current_tab()));
    follow_current_site();
#if defined(SUPERBIRD_MODULE_SITE_CUSTOMIZATIONS)
    // The top of the pane: the themes and scripts of the current tab's site, which Themes and Scripts keeps up to date.
    if (auto* site_customizations = static_cast<SiteCustomizationsModule*>(m_window.superbird().module(SiteCustomizationsModule::MODULE_ID))) {
        auto* section = site_customizations->create_sidebar_section(*pane);
        // NB: Its cog swaps the conversation for the section, to manage the site's themes and scripts.
        section->on_expanded_changed = [pane = QPointer(pane)](bool expanded, bool by_person) {
            if (pane)
                pane->set_site_section_expanded(expanded, by_person);
        };
        pane->set_site_section(section);
    }
#endif
    m_window.tab_widget().set_page_side_pane(pane, PANE_WIDTH);
    pane->focus_input();
    update_pane_button();
}

Optional<u32> AiModule::tab_marker_rgb(Ladybird::Tab& tab) const
{
    if (auto marker = AiService::the().marker_for(tab); marker.has_value())
        return marker;
    // The tabs of the site a conversation belongs to, while it follows the person elsewhere or as it goes back home.
    if (auto* pane = static_cast<AcpPane*>(m_pane.data()); pane && !pane->isHidden()) {
        auto marked = pane->marked_site();
        if (!marked.empty() && marked != Ai::BROWSER_SITE && site_of_tab(&tab) == marked)
            return Ladybird::Theme::accent().rgb() & 0xffffff;
    }
    return {};
}

// The setting that goes in an app's list of connections to start superbird-mcp.
static std::string connection_snippet()
{
    auto server = Ai::Json::object();
    server.set("command", Ai::Json::string(QCoreApplication::applicationFilePath().toStdString()));
    server.set("args", Ai::Json::array({ Ai::Json::string("--mcp") }));
    auto servers = Ai::Json::object();
    servers.set("superbird", std::move(server));
    auto root = Ai::Json::object();
    root.set("mcpServers", std::move(servers));
    return root.serialize();
}

// A heading in the dialog. NB: Bold by its font, not by markup, which a label may show as written.
static QLabel* heading(QString const& text)
{
    auto* label = new QLabel(text);
    label->setTextFormat(Qt::PlainText);
    auto font = label->font();
    font.setBold(true);
    label->setFont(font);
    return label;
}

void AiModule::show_connections()
{
    auto& service = AiService::the();
    auto* dialog = new QDialog(&m_window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle("AI connections");
    dialog->setMinimumWidth(520);
    auto* layout = new QVBoxLayout(dialog);

    layout->addWidget(heading("Connect an app"));
    auto* connect_help = new QLabel("Add this to the app's list of MCP servers (in Claude Desktop, the claude_desktop_config.json file), then restart the app. It can use your tabs right away; Stop on a tab ends what it is doing.");
    connect_help->setWordWrap(true);
    layout->addWidget(connect_help);
    auto snippet = QString::fromStdString(connection_snippet());
    auto* text = new QPlainTextEdit(snippet);
    text->setReadOnly(true);
    text->setFixedHeight(110);
    layout->addWidget(text);
    auto* copy = new QPushButton("Copy");
    QObject::connect(copy, &QPushButton::clicked, dialog, [snippet] { QApplication::clipboard()->setText(snippet); });
    layout->addWidget(copy, 0, Qt::AlignLeft);

    layout->addWidget(heading("Apps that used your tabs"));
    auto apps = service.approved_apps();
    if (apps.empty()) {
        layout->addWidget(new QLabel("No app yet."));
    } else {
        for (auto const& app : apps) {
            // The program's path under its name, so two programs with the same name can be told apart.
            auto* name = new QLabel(QString::fromStdString(app.name));
            name->setTextFormat(Qt::PlainText);
            auto* path = new QLabel(QString::fromStdString(app.id));
            path->setTextFormat(Qt::PlainText);
            path->setWordWrap(true);
            path->setTextInteractionFlags(Qt::TextSelectableByMouse);
            path->setForegroundRole(QPalette::PlaceholderText);
            auto* text_layout = new QVBoxLayout;
            text_layout->setSpacing(0);
            text_layout->addWidget(name);
            text_layout->addWidget(path);
            auto* row_layout = new QHBoxLayout;
            row_layout->addLayout(text_layout, 1);
            auto* remove = new QPushButton("Remove");
            auto id = app.id;
            QObject::connect(remove, &QPushButton::clicked, dialog, [this, dialog, id] {
                AiService::the().forget_app(id);
                dialog->close();
                show_connections();
            });
            row_layout->addWidget(remove);
            layout->addLayout(row_layout);
        }
    }
    auto* close = new QDialogButtonBox(QDialogButtonBox::Close);
    QObject::connect(close, &QDialogButtonBox::rejected, dialog, &QDialog::close);
    layout->addWidget(close);
    dialog->show();
}

static AiModule* active_module()
{
    return active_window_module<AiModule>(AiModule::MODULE_ID);
}

void AiModule::register_actions(ModuleRegistry& registry)
{
    registry.register_action(ActionDescriptor {
        .id = PANE_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "Show or hide the AI pane"sv,
        .category = "AI"sv,
        .is_available = [] {
            auto* module = active_module();
            return module && module->can_show_pane();
        },
        .trigger = [] {
            if (auto* module = active_module())
                module->toggle_pane();
        },
    });
    registry.register_action(ActionDescriptor {
        .id = CONNECTIONS_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "AI connections…"sv,
        .category = "AI"sv,
        .is_available = [] { return active_module() != nullptr; },
        .trigger = [] {
            if (auto* module = active_module())
                module->show_connections();
        },
    });
}

}
