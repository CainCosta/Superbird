/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/NonnullOwnPtr.h>
#include <AK/Optional.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

#include <QMetaObject>
#include <QPointer>
#include <QString>

#include <LibWeb/Superbird/SiteCustomization.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <string>
#include <vector>

class QWidget;

namespace Ladybird {

class BrowserWindow;
class NotificationBar;
class Tab;

}

namespace Superbird {

class ModuleRegistry;
class SiteCustomizationsSidebarSection;

// Themes and Scripts: the styles and user scripts a person keeps for a site, which run in every normal window, and
// which they manage in about:customizations. The top of the AI pane lists the ones for the current site.
class SiteCustomizationsModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = "site_customizations"sv;
    static constexpr StringView PRIVATE_THEMES_OPTION = "themes_in_private_windows"sv;

    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    // Tells every web content process what to apply. Runs again whenever the list, the module switch or the private
    // window setting changes.
    static void publish();
    static void wait_then_publish();

    // A file waiting for the person's review in about:customizations, and the new file they asked to start there.
    struct Pending {
        std::string source;
        std::string address;
        // Why the file could not be read, when it could not.
        std::string error;
        // Set by set_pending, new for every file, so an install names the file the person reviewed.
        u64 id { 0 };
    };
    static void set_pending(Optional<Pending>);
    static Optional<Pending> const& pending();
    struct Draft {
        bool is_script { false };
        std::string site;
        // An item to open in the editor instead of a new file, when set.
        Optional<int64_t> item {};
        // Set by open_page: only a page of the same kind of window takes the draft, so a private window's address never
        // reaches a normal window's page.
        bool is_private { false };
    };
    static void set_draft(Optional<Draft>);
    // The draft for a page that just opened in a window of that kind, if there is one.
    static Optional<Draft> take_draft(bool is_private);

    // A file being tried: it applies to every normal window until it is cleared, and is never saved. When it is an edit
    // of a kept item, `replacing` names the item, which stands aside while the edit is tried.
    // `owner` is who started it, and `script_tab` the tab a script was run on: a script already ran in its page, so the
    // tab is reloaded when the try ends or another one replaces it.
    static void set_trial(std::vector<Web::Superbird::SiteCustomization::Entry>, Optional<int64_t> replacing = {}, void const* owner = nullptr, Ladybird::Tab* script_tab = nullptr);
    static bool has_trial();
    static void const* trial_owner();
    // What to try for a file: one entry per theme section, or one for a script. `composed` is the script's code from
    // compose_script, and unused for a theme.
    static std::vector<Web::Superbird::SiteCustomization::Entry> trial_entries(Web::Superbird::SiteCustomization::Parsed const&, std::string composed);

    // The web page the person was last looking at in a normal window, which "Try it" reloads for a script.
    static Ladybird::Tab* last_web_tab();

    explicit SiteCustomizationsModule(Ladybird::BrowserWindow&);
    virtual ~SiteCustomizationsModule() override;

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool enabled) override;
    virtual void on_settings_changed() override;
    virtual void on_chrome_style_changed() override;
    virtual void on_tab_added(Ladybird::Tab&) override;
    virtual void on_tab_removed(Ladybird::Tab&) override;
    virtual void on_tab_replaced(Ladybird::Tab const& old_tab, Ladybird::Tab& new_tab) override;
    virtual void on_active_tab_changed(Ladybird::Tab*) override;

    // Opens about:customizations, with a new file for the current site, or an item in the editor, if asked.
    void open_page(Optional<Draft>);
    // The top of the AI pane: the current tab's site's themes and scripts, kept up to date by this module. It hides itself
    // while the module is off or the tab is not a web page. The widget is made a child of `parent`.
    SiteCustomizationsSidebarSection* create_sidebar_section(QWidget& parent);
    void install_current_page();
    Ladybird::Tab* current_web_tab() const;

    // The themes and scripts that run on the current tab's page in this window: none while the module is off or the tab
    // is not a web page, and in a private window only what private windows may use.
    struct Running {
        int themes { 0 };
        int scripts { 0 };
        bool is_empty() const { return themes == 0 && scripts == 0; }
    };
    Running running_on_current_page() const;
    // Called whenever that may have changed: another tab, a page starting or finishing loading, a change to the items,
    // the module or its settings. The AI button lights up by it.
    Function<void()> on_running_changed;

private:
    struct TabState {
        AK_ALLOC_WITH_KMALLOC;

        QPointer<Ladybird::Tab> tab;
        Optional<u64> navigation_listener_id;
        QMetaObject::Connection loaded_connection;
        QPointer<Ladybird::NotificationBar> bar;
    };

    bool is_enabled() const;
    void install();
    void uninstall();
    void attach(Ladybird::Tab&);
    void attach_view(TabState&);
    void detach(Ladybird::Tab&);
    TabState* state_for(Ladybird::Tab*);
    void page_finished_loading(TabState&);
    // `rows_changed` when the items may have changed; otherwise only a change of site makes the rows again.
    void refresh_sidebar_sections(bool rows_changed = false);
    void offer_install(TabState&, QString const& address);
    void reload_for_script_change();
    void dismiss_bar(TabState&);

    Ladybird::BrowserWindow& m_window;
    HashMap<Ladybird::Tab*, NonnullOwnPtr<TabState>> m_tabs;
    Vector<QPointer<SiteCustomizationsSidebarSection>> m_sections;
    // The items changed while the sections showed no site, so their rows are made again when they next show one.
    bool m_section_rows_stale { false };
    // The current tab, whose favicon changes show in the sections.
    QPointer<Ladybird::Tab> m_favicon_tab;
    QMetaObject::Connection m_favicon_connection;
    size_t m_store_observer_id { 0 };
    // The item deleted last from the AI pane, which its Undo puts back.
    Optional<SiteCustomizations::Item> m_last_removed;
};

}
