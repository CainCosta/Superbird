/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Optional.h>
#include <AK/Types.h>
#include <AK/kmalloc.h>
#include <LibURL/Forward.h>
#include <LibWebView/TabPerformanceStats.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>
#include <UI/Qt/Superbird/Modules/AI/Core/McpSession.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageInspect.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageSnapshot.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Wire.h>
#include <LibWeb/Superbird/SiteCustomization.h>

#include <QHash>
#include <QRect>
#include <QObject>
#include <QPointer>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class QSocketNotifier;
class QTimer;

namespace Ladybird {
class BrowserWindow;
class NotificationBar;
class RemoteView;
class Tab;
}

namespace Superbird {

class AiModule;

// The one AI connection of the browser, shared by all windows: listens on a private socket for superbird-mcp and does what the tools ask in the tabs of normal windows.
class AiService final : public QObject {
public:
    AK_ALLOC_WITH_KMALLOC;

    static AiService& the();

    void add_window(AiModule&);
    void remove_window(AiModule&);
    // Listens while AI is on and a window exists, and stops, closing every connection, otherwise.
    void refresh();

    std::vector<Ai::ApprovedApp> const& approved_apps();
    void forget_app(std::string const& id);

    // Ends every call in progress and any try of a theme or script.
    void stop();

    Optional<u32> marker_for(Ladybird::Tab&) const;

    // A page opened `tab` from `opener` (a link, window.open). `person_tab` was the window's current tab then. A tab
    // opened from one in the AI workspace joins it, so what an AI does never takes the person's window over.
    void note_opener(Ladybird::Tab& tab, Ladybird::Tab& opener, Ladybird::Tab* person_tab);

    // Versions of a theme an agent offers the person to compare, with offer_theme_options. Each shows as a card in the
    // AI pane that runs the agent; hovering one shows it on the page, and only the one the person clicks is saved.
    struct ThemeOption {
        std::string label;
        std::string description;
        // Colors the theme sets, as #rrggbb, for the card.
        std::vector<std::string> swatches;
    };
    struct ThemeOffer {
        uint64_t id { 0 };
        std::string app_name;
        // The site of the tab the options are for, as the pane keeps its conversations.
        std::string site;
        std::vector<ThemeOption> options;
    };
    // The AI pane `key` runs an agent in the process group `process_group`: what that agent offers shows through `show`,
    // which says whether the pane could tell which of its conversations the offer came from.
    void add_offer_host(void const* key, int64_t process_group, std::function<bool(ThemeOffer)> show);
    // Forgets the pane's agents, and the offers they made.
    void remove_offer_host(void const* key);
    // Shows an option of an offer on the page, without saving it, or takes the one showing away (index empty).
    void preview_theme_option(uint64_t offer, std::optional<size_t> index);
    // Saves an option of an offer as the person's theme and forgets the offer. Calls back with what to tell the agent,
    // or nothing when the offer is gone.
    void pick_theme_option(uint64_t offer, size_t index, std::function<void(std::optional<std::string> message)>);
    // Forgets an offer the person did not pick from.
    void drop_theme_offer(uint64_t offer);

private:
    struct Client;
    struct Driven;
    using Json = Ai::Json;
    using Done = std::function<void(Ai::ToolResult)>;

    AiService();
    ~AiService() override;

    bool is_on() const;
    void start_listening();
    void stop_listening();
    void accept_connections();
    void read_from(uint64_t client_id);
    void flush(Client&);
    void drop_client(uint64_t client_id);

    void handle_request(Client&, Ai::WireRequest);
    // Answers a request at once, without running it.
    void answer_now(uint64_t client_id, int64_t request_id, Ai::ToolResult);
    void run_request(uint64_t client_id, Ai::WireRequest);
    void finish(uint64_t call_id, Ai::ToolResult);
    // Whether the call the tools are working for now is still wanted: it is not once it was answered, which Stop, the
    // app going away and turning AI off all do. Taken when a tool starts and checked when its page answers.
    std::function<bool()> call_alive() const;
    // Whether an AI may still use the tab: it is in a normal window and shows a page an AI may see.
    bool is_tab_usable(Ladybird::Tab&);
    void remove_driven_entries();
    // Takes the marker and Stop bar off the tabs of the entries it picks.
    void remove_driven_if(std::function<bool(Driven const&)> const&);

    void load_approvals();
    void save_approvals();

    // The tools.
    void run_tool(std::string const& name, Json const& arguments, std::string const& app_name, Done);
    void list_tabs(Done);
    void open_tab(Json const&, Done);
    void select_tab(Json const&, Done);
    void close_tab(Json const&, Done);
    void navigate(Json const&, std::string const& app_name, Done);
    void read_tree(Json const&, std::string const& app_name, std::string const& tool, Done);
    void screenshot(Json const&, std::string const& app_name, Done);
    void wait_for(Json const&, std::string const& app_name, Done);
    void act_on_element(std::string const& tool, Json const&, std::string const& app_name, Done);
    void send_key(Ladybird::Tab&, Ai::KeyPress const&);
    void press_key(Json const&, std::string const& app_name, Done);
    void scroll(Json const&, std::string const& app_name, Done);
    void handle_dialog(Json const&, std::string const& app_name, Done);
    void show_ai_workspace(Done);
    // Whether a tab is in its window's AI workspace.
    bool is_in_ai_workspace(Ladybird::BrowserWindow&, Ladybird::Tab&);
    // Makes the tab the current one of its window, unless it is in the AI workspace, which the person may not be
    // looking at: an AI never switches their workspace for them.
    void bring_forward_unless_ai(Ladybird::BrowserWindow&, Ladybird::Tab&);

    // The developer tools, in AiDevTools.cpp. False when the name is not one of them.
    bool run_dev_tool(std::string const& name, Json const&, std::string const& app_name, Done);
    // Sends a request to the tab's view in the Hub (see Hub/SuperbirdDevTools.h) and calls back with its answer, or
    // with nothing when the page did not answer in time or the call ended.
    void devtools_request(Ladybird::Tab&, Json request, std::function<void(std::optional<Json>)>);
    struct DevWatch;
    // Starts listening to the tab's console and network, the first time, and calls back once the page does.
    void watch_tab(Ladybird::Tab&, std::function<void(DevWatch*)>);
    // Stops listening to every tab's console and network, and forgets what was kept, as when AI is turned off.
    void forget_dev_watches();
    void console_logs(Json const&, std::string const& app_name, Done);
    void network_log(Json const&, std::string const& app_name, Done);
    void cookies(Json const&, std::string const& app_name, Done);
    void storage(Json const&, std::string const& app_name, Done);
    void evaluate(Json const&, std::string const& app_name, Done);
    void get_html(Json const&, std::string const& app_name, Done);
    void layout(Json const&, std::string const& app_name, Done);
    void accessibility_audit(Json const&, std::string const& app_name, Done);
    void element_screenshot(Ladybird::Tab&, std::string const& ref, bool scrolled, Done);
    void full_page_screenshot(Ladybird::Tab&, Done);
    // A picture of what a tab that is not showing would show, or of a box of it in CSS pixels, painted by the page.
    void hidden_screenshot(Ladybird::Tab&, std::optional<QRect> box, Done);
    void pointer_click(Json const&, std::string const& app_name, bool at_point, Done);
    void drag(Json const&, std::string const& app_name, Done);
    void survey_site(Json const&, std::string const& app_name, Done);
    void check_scope(Json const&, std::string const& app_name, Done);
    void list_downloads(Done);
    void debugger_tool(std::string const& name, Json const&, std::string const& app_name, Done);
    void performance_stats(Json const&, std::string const& app_name, Done);
    void keyboard_nav_audit(Json const&, std::string const& app_name, Done);
    // Runs Superbird's own JavaScript in the page and calls back with the text it gave, or nothing.
    void run_own_javascript(Ladybird::Tab&, std::string code, std::function<void(std::optional<std::string>)>);
    QHash<Ladybird::RemoteView*, std::shared_ptr<WebView::TabPerformanceStats>> m_performance;

    // Opens a tab for the AI's own use, in the AI workspace when there is one, in the background otherwise.
    Ladybird::Tab* open_ai_tab(Ladybird::BrowserWindow&, URL::URL const&);

    // The site tools, in AiSiteTools.cpp. Nothing when the name is not one of them.
    bool run_site_tool(std::string const& name, Json const&, std::string const& app_name, Done);
    void list_customizations(Json const&, Done);
    void get_customization(Json const&, Done);
    void site_guide(Json const&, Done);
    void inspect_page(Json const&, std::string const& app_name, Done);
    void computed_style(Json const&, std::string const& app_name, Done);
    void with_page_inspector(Json const&, std::string const& app_name, std::function<void(Ai::PageInspector&, Done)> use, Done);
    void try_customization(bool is_script, Json const&, std::string const& app_name, Done);
    void end_try(Done);
    void save_customization(bool is_script, Json const&, std::string const& app_name, Done);
    void set_customization_enabled(Json const&, Done);
    void offer_theme_options(Json const&, std::string const& app_name, Done);
    // The process group and launching processes of a connected app, nearest first; empty when it is gone.
    std::vector<int64_t> lineage_of(uint64_t client_id) const;
    // Takes the try in progress off the page, and reloads the tab if a script was being tried.
    void end_trial();

    struct Target {
        Ladybird::Tab* tab { nullptr };
        Ladybird::BrowserWindow* window { nullptr };
    };
    // The tab the arguments name, or the one showing in the front window; nothing, with the words to tell the AI, when
    // an AI may not use it.
    Optional<Target> resolve_tab(Json const&, std::string& problem);
    // The same, telling the AI through done when there is none.
    Optional<Target> resolve_tab(Json const&, Done const&);
    std::string tab_id_for(Ladybird::Tab&);
    Ladybird::BrowserWindow* front_window() const;
    // Reads the page's tree and calls back with it, or with nothing when the page did not answer.
    void fetch_tree(Ladybird::Tab&, std::function<void(std::optional<Ai::PageTree>)>);
    void mark_driven(Ladybird::Tab&, std::string const& app_name);
    void sweep_driven();
    void tab_markers_changed(Ladybird::Tab&);

    std::vector<AiModule*> m_windows;

    int m_listen_fd { -1 };
    QSocketNotifier* m_listen_notifier { nullptr };
    std::string m_listening_path;
    std::map<uint64_t, std::unique_ptr<Client>> m_clients;
    uint64_t m_next_client_id { 1 };

    struct InFlight {
        uint64_t client_id { 0 };
        int64_t request_id { 0 };
    };
    std::map<uint64_t, InFlight> m_in_flight;
    uint64_t m_next_call_id { 1 };
    // The call, and its app, that the tool running now works for; nothing between calls.
    uint64_t m_current_call { 0 };
    std::string m_current_app_id;

    Ai::ApprovedApps m_approvals;
    bool m_approvals_loaded { false };

    std::vector<std::pair<QPointer<Ladybird::Tab>, int>> m_tab_ids;
    // Which tab opened which, for list_tabs.
    std::vector<std::pair<QPointer<Ladybird::Tab>, QPointer<Ladybird::Tab>>> m_openers;
    int m_next_tab_id { 1 };

    // The theme or script an AI is trying on a tab, which is never saved.
    struct Trial {
        QPointer<Ladybird::Tab> tab;
        bool is_script { false };
    };
    std::optional<Trial> m_trial;
    QTimer* m_trial_timer { nullptr };

    // The theme options agents offered that the person has not picked from yet, and the panes that show them.
    struct PendingOffer {
        void const* host { nullptr };
        std::string app_name;
        std::vector<std::string> sources;
        std::optional<int64_t> replacing;
    };
    std::map<uint64_t, PendingOffer> m_offers;
    // The offer whose option is on the page now, or 0.
    uint64_t m_previewing_offer { 0 };
    uint64_t m_next_offer_id { 1 };
    struct OfferHost {
        void const* key { nullptr };
        int64_t process_group { 0 };
        std::function<bool(ThemeOffer)> show;
    };
    std::vector<OfferHost> m_offer_hosts;
    // The client the tool running now works for; 0 between calls.
    uint64_t m_current_client { 0 };

    std::vector<std::unique_ptr<Driven>> m_driven;
    QTimer* m_sweep_timer { nullptr };

    struct ViewState;
    QHash<Ladybird::RemoteView*, ViewState*> m_view_states;
    QHash<Ladybird::RemoteView*, DevWatch*> m_dev_watches;
};

}
