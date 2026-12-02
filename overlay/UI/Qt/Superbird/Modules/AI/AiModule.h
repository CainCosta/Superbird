/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

#include <QMetaObject>
#include <QPointer>

#include <optional>
#include <string>
#include <vector>

class QAction;
class QToolButton;
class QWidget;

namespace Ladybird {
class BrowserWindow;
}

namespace Superbird {

namespace Ai {
struct AcpAgent;
struct AcpConfigValue;
}

class ModuleRegistry;
class SiteCustomizationsModule;

// AI: lets apps such as Claude Desktop, and the agents in its own pane, read the tabs of normal windows and click, type and open tabs in them through
// one Model Context Protocol connection. It is off until the person turns it on; then apps connect without asking.
class AiModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = "ai"sv;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit AiModule(Ladybird::BrowserWindow&);
    virtual ~AiModule() override;

    virtual StringView id() const override { return MODULE_ID; }
    virtual void on_enabled_changed(bool) override;
    virtual void on_settings_changed() override;
    virtual void on_chrome_style_changed() override;
    virtual Optional<u32> tab_marker_rgb(Ladybird::Tab&) const override;
    virtual void on_pending_opener(Ladybird::Tab*) override;
    virtual void on_tab_added(Ladybird::Tab&) override;
    virtual void on_active_tab_changed(Ladybird::Tab*) override;

    Ladybird::BrowserWindow& window() { return m_window; }
    // Shows which apps may use the tabs, takes an approval back, and tells how to connect an app.
    void show_connections();
    // Shows the AI pane beside the page, under the toolbar, or hides it. Normal windows only, and only while AI is on.
    // The brain button on the toolbar does the same.
    bool can_show_pane() const;
    void toggle_pane();

    // The AI's own folder, where the agents in the pane work: the one set in Settings, or the system's place for an
    // app's data (~/Library/Application Support/Superbird/AI on macOS, ~/.local/share/Superbird/AI on Linux).
    static std::string ai_folder();
    struct PreparedFolder {
        std::string path;
        // Whether Superbird's instructions for the agents are in it. They are not in a folder of the person's own.
        bool has_instructions { false };
    };
    // Makes the folder if need be and, when the folder is Superbird's (the usual one, or one new or empty), writes
    // Superbird's instructions for the agents in it (AGENTS.md, CLAUDE.md). Never in the home folder. Nothing, with the
    // words to tell the person, when the folder cannot be made.
    static std::optional<PreparedFolder> prepare_ai_folder(std::string& problem);
    // Whether the agents in the pane run commands without asking. On unless the person turns it off in Settings; then
    // only commands and files outside the AI folder ask, and the browser and the AI folder's files still never do.
    static bool agents_run_freely();
    // The model and effort picked in Settings for an agent, as the values of its session's config options, the model
    // first. A choice left to the agent is left out.
    static std::vector<Ai::AcpConfigValue> agent_config_values(Ai::AcpAgent const&);
    // Sets the folder in Settings.
    static void set_ai_folder(std::string const&);
    // Shows the AI folder in the file manager, or picks another, for the buttons beside it in Settings.
    static void open_ai_folder();
    static void choose_ai_folder();
    // Whether the pane shows the tools agents use, and the ones that fail. Off unless the person turns it on in Settings.
    static bool shows_tool_calls();

private:
    // The tab that is opening the next one, and the tab the person had then.
    QPointer<Ladybird::Tab> m_pending_opener;
    QPointer<Ladybird::Tab> m_person_tab;
    void update_pane_button();
    // The brain's color and the tooltip: the accent while a theme or script runs on the current tab's page, as a lit
    // extension button, with the tooltip saying what runs.
    void update_pane_look();
    // Follows what Themes and Scripts runs on the current page. Only once the window is made, as the modules are made
    // with it and the window cannot be asked for them before.
    void follow_site_customizations();
    void remove_pane();
    bool pane_is_shown() const;

    Ladybird::BrowserWindow& m_window;
    QPointer<QWidget> m_pane;
    QPointer<QAction> m_pane_action;
    QPointer<QToolButton> m_pane_button;
    SiteCustomizationsModule* m_site_customizations { nullptr };
    bool m_follows_site_customizations { false };

    // The pane shows the conversation of the current tab's site, which can change with the tab or as it goes elsewhere.
    void follow_current_site();
    void update_pane_site();
    QPointer<Ladybird::Tab> m_site_tab;
    QMetaObject::Connection m_site_title_connection;
    QMetaObject::Connection m_site_loading_connection;
    QMetaObject::Connection m_site_icon_connection;
};

}
