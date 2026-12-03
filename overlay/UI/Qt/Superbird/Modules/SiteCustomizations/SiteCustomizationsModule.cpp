/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibWeb/Superbird/SiteCustomizationState.h>
#include <LibWebView/Application.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/NotificationBar.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Core/ActiveWindowModule.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsList.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsPage.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Tab.h>

#include <QAction>
#include <QBoxLayout>
#include <QTimer>

namespace Superbird {

using namespace SiteCustomizations;
namespace Sc = Web::Superbird::SiteCustomization;

static constexpr StringView OPEN_ACTION_ID = "site_customizations.open"sv;
static constexpr StringView NEW_THEME_ACTION_ID = "site_customizations.new_theme"sv;
static constexpr StringView NEW_SCRIPT_ACTION_ID = "site_customizations.new_script"sv;
static constexpr StringView INSTALL_ACTION_ID = "site_customizations.install_page"sv;
static constexpr StringView ACTION_CATEGORY = "Themes and Scripts"sv;

static constexpr Array<ModuleOption, 1> OPTIONS { {
    { .id = SiteCustomizationsModule::PRIVATE_THEMES_OPTION, .label = "Apply themes in private windows"sv, .description = "Scripts never run in private windows. Themes stay out of them unless this is on."sv, .default_value = "false"sv },
} };

static Optional<SiteCustomizationsModule::Pending> s_pending;
static Optional<SiteCustomizationsModule::Draft> s_draft;
static QPointer<Ladybird::Tab> s_last_web_tab;
static std::vector<Sc::Entry> s_trial;
static Optional<int64_t> s_trial_replacing;
static void const* s_trial_owner { nullptr };
static std::vector<QPointer<Ladybird::Tab>> s_trial_script_tabs;
static u64 s_next_pending_id { 1 };

static bool is_web_page(URL::URL const& url)
{
    return url.scheme() == "http"sv || url.scheme() == "https"sv;
}

// Whether an address names a file to install, by the end of its path.
static Optional<Kind> kind_of_address(QString const& address)
{
    auto end = address.indexOf('?');
    if (auto fragment = address.indexOf('#'); fragment >= 0 && (end < 0 || fragment < end))
        end = fragment;
    auto path = end < 0 ? address : address.left(end);
    if (path.endsWith(".user.css", Qt::CaseInsensitive))
        return Kind::Theme;
    if (path.endsWith(".user.js", Qt::CaseInsensitive))
        return Kind::Script;
    return {};
}

ModuleInfo SiteCustomizationsModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Themes and Scripts"sv,
        .description = "Keep a theme or a user script for a site and Superbird applies it every time you visit. Themes are written in UserCSS and scripts have a standard user script header. Both are saved here and managed in about:customizations, whether or not an AI app is connected."sv,
        .enabled_by_default = true,
        .options = OPTIONS.span(),
        .shortcuts = {},
    };
}

void SiteCustomizationsModule::wait_then_publish()
{
    if (Ladybird::HubConnection::the_if_connected()) {
        publish();
        return;
    }
    QTimer::singleShot(50, [] { wait_then_publish(); });
}

void SiteCustomizationsModule::publish()
{
    if (!Ladybird::HubConnection::the_if_connected())
        return;
    auto themes_in_private = WindowHost::module_option_is_on(MODULE_ID, PRIVATE_THEMES_OPTION);
    auto enabled = ModuleRegistry::the().is_enabled(MODULE_ID);
    auto& model = Store::the().model();
    auto normal = std::string("[]");
    if (enabled) {
        auto entries = model.entries(Audience::Normal, themes_in_private);
        if (!s_trial.empty()) {
            // NB: An edit being tried takes the place of the kept item, so the page does not get both.
            if (s_trial_replacing.has_value())
                std::erase_if(entries, [](auto const& entry) { return entry.id == *s_trial_replacing; });
            entries.insert(entries.end(), s_trial.begin(), s_trial.end());
        }
        normal = Sc::entries_to_json(entries);
    }
    auto for_private = enabled ? model.entries_json(Audience::Private, themes_in_private) : std::string("[]");
    // NB: The web content processes belong to the Hub, so it holds the lists and tells them.
    Ladybird::HubConnection::the().async_set_site_customizations(
        String::from_utf8_with_replacement_character(StringView { normal.data(), normal.size() }),
        String::from_utf8_with_replacement_character(StringView { for_private.data(), for_private.size() }));
}

void SiteCustomizationsModule::set_trial(std::vector<Sc::Entry> entries, Optional<int64_t> replacing, void const* owner, Ladybird::Tab* script_tab)
{
    auto earlier_tabs = std::exchange(s_trial_script_tabs, {});
    s_trial = AK::move(entries);
    s_trial_replacing = s_trial.empty() ? Optional<int64_t> {} : replacing;
    s_trial_owner = s_trial.empty() ? nullptr : owner;
    if (script_tab && !s_trial.empty())
        s_trial_script_tabs.push_back(script_tab);
    publish();
    // NB: A script tried earlier already ran in its page, so only a reload takes it away; the tab the new try runs on
    //     is reloaded by whoever started it.
    for (auto const& tab : earlier_tabs) {
        if (tab && tab.data() != script_tab)
            tab->view().reload();
    }
}

void const* SiteCustomizationsModule::trial_owner()
{
    return s_trial_owner;
}

std::vector<Sc::Entry> SiteCustomizationsModule::trial_entries(Sc::Parsed const& parsed, std::string composed)
{
    Sc::Entry entry;
    entry.id = -1;
    entry.kind = parsed.kind;
    entry.no_frames = parsed.no_frames;
    std::vector<Sc::Entry> entries;
    if (parsed.kind == Sc::Kind::Theme) {
        for (auto const& section : parsed.sections) {
            auto section_entry = entry;
            section_entry.includes = section.patterns;
            section_entry.content = Sc::force_important(section.css);
            entries.push_back(AK::move(section_entry));
        }
    } else {
        entry.content = AK::move(composed);
        entry.includes = parsed.includes;
        entry.excludes = parsed.excludes;
        entries.push_back(AK::move(entry));
    }
    return entries;
}

bool SiteCustomizationsModule::has_trial()
{
    return !s_trial.empty();
}

void SiteCustomizationsModule::set_pending(Optional<Pending> pending)
{
    if (pending.has_value())
        pending->id = s_next_pending_id++;
    s_pending = AK::move(pending);
}

Optional<SiteCustomizationsModule::Pending> const& SiteCustomizationsModule::pending()
{
    return s_pending;
}

void SiteCustomizationsModule::set_draft(Optional<Draft> draft)
{
    s_draft = AK::move(draft);
}

Optional<SiteCustomizationsModule::Draft> SiteCustomizationsModule::take_draft(bool is_private)
{
    if (!s_draft.has_value() || s_draft->is_private != is_private)
        return {};
    auto draft = AK::move(s_draft);
    s_draft = {};
    return draft;
}

Ladybird::Tab* SiteCustomizationsModule::last_web_tab()
{
    return s_last_web_tab.data();
}

namespace {

// Routes the commands from the action bus to the active window's module.
SiteCustomizationsModule* active_module()
{
    return active_window_module<SiteCustomizationsModule>(SiteCustomizationsModule::MODULE_ID);
}

std::string to_std(ByteString const& text)
{
    return std::string(text.characters(), text.length());
}

bool can_start_draft()
{
    auto* module = active_module();
    return ModuleRegistry::the().is_enabled(SiteCustomizationsModule::MODULE_ID) && module && module->current_web_tab();
}

// Opens a new theme or script for the site of the active window's web page.
void start_draft(bool is_script)
{
    auto* module = active_module();
    auto* tab = module ? module->current_web_tab() : nullptr;
    if (!tab)
        return;
    module->open_page(SiteCustomizationsModule::Draft { .is_script = is_script, .site = to_std(tab->url().to_byte_string()), .item = {}, .is_private = false });
}

}

void SiteCustomizationsModule::register_actions(ModuleRegistry& registry)
{
    SiteCustomizationsPage::register_page();
    Web::Superbird::use_ecmascript_regular_expressions();

    // NB: Whatever changes the list, a page or a command, reaches the web content processes from here.
    Store::the().add_observer([] { publish(); });
    // NB: Modules register before the connection to the Hub exists, so the first publish waits for it.
    wait_then_publish();

    registry.register_action(ActionDescriptor {
        .id = OPEN_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "Open Themes and Scripts"sv,
        .category = ACTION_CATEGORY,
        .is_available = [] { return ModuleRegistry::the().is_enabled(MODULE_ID); },
        .trigger = [] {
            if (auto* module = active_module())
                module->open_page({});
        },
    });
    registry.register_action(ActionDescriptor {
        .id = NEW_THEME_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "New Theme for This Site"sv,
        .category = ACTION_CATEGORY,
        .is_available = [] { return can_start_draft(); },
        .trigger = [] { start_draft(false); },
    });
    registry.register_action(ActionDescriptor {
        .id = NEW_SCRIPT_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "New Script for This Site"sv,
        .category = ACTION_CATEGORY,
        .is_available = [] { return can_start_draft(); },
        .trigger = [] { start_draft(true); },
    });
    registry.register_action(ActionDescriptor {
        .id = INSTALL_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "Install This Page as a Theme or Script"sv,
        .category = ACTION_CATEGORY,
        .is_available = [] {
            auto* module = active_module();
            auto* tab = module ? module->current_web_tab() : nullptr;
            return ModuleRegistry::the().is_enabled(MODULE_ID) && tab && kind_of_address(qstring_from_ak_string(tab->url().to_byte_string())).has_value();
        },
        .trigger = [] {
            if (auto* module = active_module())
                module->install_current_page();
        },
    });
}

SiteCustomizationsModule::SiteCustomizationsModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    // A change from anywhere, here, about:customizations or an AI app, shows in the AI pane's list.
    m_store_observer_id = Store::the().add_observer([this] { refresh_sidebar_sections(true); });

    if (is_enabled())
        install();
}

SiteCustomizationsModule::~SiteCustomizationsModule()
{
    Store::the().remove_observer(m_store_observer_id);
    uninstall();
    QObject::disconnect(m_favicon_connection);
    // NB: A section left in a pane that outlives this module no longer calls it.
    for (auto& section : m_sections) {
        if (!section)
            continue;
        section->on_set_enabled = nullptr;
        section->on_remove = nullptr;
        section->on_undo_remove = nullptr;
        section->on_open_all = nullptr;
        section->current_tab = nullptr;
        section->set_expanded(false);
        section->hide();
    }
}

bool SiteCustomizationsModule::is_enabled() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID);
}

void SiteCustomizationsModule::install()
{
    for (int index = 0; index < m_window.tab_count(); ++index) {
        if (auto* tab = m_window.tab_at(index))
            attach(*tab);
    }
}

void SiteCustomizationsModule::uninstall()
{
    Vector<Ladybird::Tab*> tabs;
    for (auto const& it : m_tabs)
        tabs.append(it.key);
    for (auto* tab : tabs)
        detach(*tab);
}

void SiteCustomizationsModule::on_enabled_changed(bool enabled)
{
    if (enabled) {
        install();
    } else {
        uninstall();
    }
    publish();
    refresh_sidebar_sections();
}

void SiteCustomizationsModule::on_settings_changed()
{
    publish();
    refresh_sidebar_sections();
}

void SiteCustomizationsModule::on_chrome_style_changed()
{
    // NB: The site's stand-in icon takes the panel's colors.
    refresh_sidebar_sections();
}

SiteCustomizationsModule::TabState* SiteCustomizationsModule::state_for(Ladybird::Tab* tab)
{
    auto it = m_tabs.find(tab);
    return it == m_tabs.end() ? nullptr : it->value.ptr();
}

void SiteCustomizationsModule::attach(Ladybird::Tab& tab)
{
    if (!is_enabled() || m_tabs.contains(&tab))
        return;
    auto state = make<TabState>();
    state->tab = &tab;
    auto& state_ref = *state;
    m_tabs.set(&tab, AK::move(state));

    if (tab.is_loaded()) {
        attach_view(state_ref);
    } else {
        state_ref.loaded_connection = QObject::connect(&tab, &Ladybird::Tab::loaded, &m_window, [this, tab = QPointer(&tab)] {
            if (!tab)
                return;
            if (auto* state = state_for(tab.data()); state && !state->navigation_listener_id.has_value())
                attach_view(*state);
        });
    }
}

void SiteCustomizationsModule::attach_view(TabState& state)
{
    auto* tab = state.tab.data();
    if (!tab || !tab->is_loaded() || state.navigation_listener_id.has_value())
        return;

    state.navigation_listener_id = tab->view().add_navigation_listener({
        .on_load_start = [this, tab = QPointer(tab)](URL::URL const&) {
            if (!tab)
                return;
            if (auto* state = state_for(tab.data()))
                dismiss_bar(*state);
            if (tab.data() == m_window.current_tab())
                refresh_sidebar_sections();
        },
        .on_load_finish = [this, tab = QPointer(tab)](URL::URL const&) {
            if (!tab)
                return;
            if (auto* state = state_for(tab.data()))
                page_finished_loading(*state);
        },
    });

    if (tab == m_window.current_tab())
        refresh_sidebar_sections();
}

void SiteCustomizationsModule::detach(Ladybird::Tab& tab)
{
    auto state = m_tabs.take(&tab);
    if (!state.has_value())
        return;
    auto& tab_state = **state;
    QObject::disconnect(tab_state.loaded_connection);
    dismiss_bar(tab_state);
    if (tab_state.navigation_listener_id.has_value() && tab.is_loaded())
        tab.view().remove_navigation_listener(*tab_state.navigation_listener_id);
}

void SiteCustomizationsModule::on_tab_added(Ladybird::Tab& tab)
{
    attach(tab);
}

void SiteCustomizationsModule::on_tab_removed(Ladybird::Tab& tab)
{
    detach(tab);
}

void SiteCustomizationsModule::on_tab_replaced(Ladybird::Tab const& old_tab, Ladybird::Tab& new_tab)
{
    detach(const_cast<Ladybird::Tab&>(old_tab));
    attach(new_tab);
}

void SiteCustomizationsModule::on_active_tab_changed(Ladybird::Tab* tab)
{
    // NB: Only a normal window's tab, as a script being tried never runs in a private one.
    if (tab && tab->is_loaded() && is_web_page(tab->url()) && m_window.is_private() == WebView::IsPrivate::No)
        s_last_web_tab = tab;
    refresh_sidebar_sections();
}

Ladybird::Tab* SiteCustomizationsModule::current_web_tab() const
{
    auto* tab = m_window.current_tab();
    if (tab && tab->is_loaded() && is_web_page(tab->url()))
        return tab;
    return nullptr;
}

void SiteCustomizationsModule::page_finished_loading(TabState& state)
{
    auto* tab = state.tab.data();
    if (!tab)
        return;
    if (is_web_page(tab->url()) && tab == m_window.current_tab() && m_window.is_private() == WebView::IsPrivate::No)
        s_last_web_tab = tab;
    if (tab == m_window.current_tab())
        refresh_sidebar_sections();
    auto address = qstring_from_ak_string(tab->url().to_byte_string());
    if (is_web_page(tab->url()) && kind_of_address(address).has_value())
        offer_install(state, address);
}

SiteCustomizationsSidebarSection* SiteCustomizationsModule::create_sidebar_section(QWidget& parent)
{
    // NB: Made in its parent, so that showing it never makes a window of its own.
    auto* section = new SiteCustomizationsSidebarSection(&parent);
    section->on_set_enabled = [this](int64_t id, bool enabled) {
        auto const* item = Store::the().model().find(id);
        auto is_script = item && item->kind == Kind::Script;
        Store::the().set_enabled(id, enabled);
        if (is_script)
            reload_for_script_change();
    };
    section->on_remove = [this](int64_t id) -> SiteCustomizationsSidebarSection::Removed {
        auto const* item = Store::the().model().find(id);
        if (!item)
            return {};
        auto parsed = Sc::parse(item->kind, item->source);
        SiteCustomizationsSidebarSection::Removed removed {
            .name = parsed.name.empty() ? QStringLiteral("Unnamed") : QString::fromStdString(parsed.name),
            .warning = {},
        };
        m_last_removed = *item;
        auto ran_as_script = item->kind == Kind::Script && item->enabled;
        removed.warning = QString::fromStdString(Store::the().remove(id));
        if (ran_as_script)
            reload_for_script_change();
        return removed;
    };
    section->on_undo_remove = [this]() -> QString {
        if (!m_last_removed.has_value())
            return {};
        // NB: Kept until it is back, so a failed Undo can be tried again.
        auto item = *m_last_removed;
        // NB: It comes back as a new item with the same file, switch and libraries; its earlier versions are gone.
        auto& store = Store::the();
        auto outcome = store.install(item.kind, item.source, item.made_by);
        if (!outcome.ok())
            return QString::fromStdString(outcome.error);
        m_last_removed.clear();
        store.set_libraries(outcome.id, AK::move(item.libraries));
        if (!item.enabled)
            store.set_enabled(outcome.id, false);
        if (item.kind == Kind::Script && item.enabled)
            reload_for_script_change();
        return {};
    };
    section->current_tab = [this] { return current_web_tab(); };
    section->on_open_all = [this] { open_page({}); };
    m_sections.append(section);
    refresh_sidebar_sections();
    return section;
}

// A theme comes and goes at once, but a script already ran in the page, so the page is loaded again for a change to one
// to show, as content blocking does when it is switched for a site.
void SiteCustomizationsModule::reload_for_script_change()
{
    if (auto* tab = current_web_tab(); tab && m_window.is_private() == WebView::IsPrivate::No)
        tab->view().reload();
}

SiteCustomizationsModule::Running SiteCustomizationsModule::running_on_current_page() const
{
    Running running;
    auto* tab = is_enabled() ? current_web_tab() : nullptr;
    if (!tab)
        return running;
    auto url = to_std(tab->url().to_byte_string());
    auto audience = m_window.is_private() == WebView::IsPrivate::Yes ? Audience::Private : Audience::Normal;
    for (auto const* item : Store::the().model().active_for(url, audience, WindowHost::module_option_is_on(MODULE_ID, PRIVATE_THEMES_OPTION)))
        ++(item->kind == Kind::Theme ? running.themes : running.scripts);
    return running;
}

void SiteCustomizationsModule::refresh_sidebar_sections(bool rows_changed)
{
    // NB: Every change to what runs on the current page comes through here, so the AI button hears of it here too.
    if (on_running_changed)
        on_running_changed();

    m_sections.remove_all_matching([](auto const& section) { return !section; });

    auto* tab = m_window.current_tab();
    if (tab != m_favicon_tab.data()) {
        QObject::disconnect(m_favicon_connection);
        m_favicon_tab = tab;
        // NB: A page's icon comes in after it loads.
        if (tab)
            m_favicon_connection = QObject::connect(tab, &Ladybird::Tab::favicon_changed, &m_window, [this] { refresh_sidebar_sections(); });
    }
    if (m_sections.is_empty())
        return;

    auto* web_tab = is_enabled() ? current_web_tab() : nullptr;
    // NB: A change made while no site shows (in about:customizations, say) still reaches the rows when one does.
    rows_changed = rows_changed || m_section_rows_stale;
    m_section_rows_stale = rows_changed && !web_tab;
    SiteCustomizationsSite site {
        .url = web_tab ? to_std(web_tab->url().to_byte_string()) : std::string {},
        .host = web_tab ? qstring_from_ak_string(web_tab->url().serialized_host()) : QString {},
        .favicon = web_tab ? web_tab->favicon() : QIcon {},
        .is_private = m_window.is_private() == WebView::IsPrivate::Yes,
        .themes_in_private_windows = WindowHost::module_option_is_on(MODULE_ID, PRIVATE_THEMES_OPTION),
    };
    for (auto& section : m_sections) {
        // NB: Hidden while the module is off or the tab is not a web page, so the conversation takes the whole pane.
        // NB: A section that took the whole pane gives it back first, so the pane is never left empty.
        if (!web_tab)
            section->set_expanded(false);
        section->setVisible(web_tab != nullptr);
        if (web_tab)
            section->set_site(site, rows_changed);
    }
}

void SiteCustomizationsModule::dismiss_bar(TabState& state)
{
    if (!state.bar)
        return;
    if (auto* tab = state.tab.data(); tab && tab->layout())
        tab->layout()->removeWidget(state.bar);
    state.bar->hide();
    state.bar->deleteLater();
    state.bar = nullptr;
}

void SiteCustomizationsModule::offer_install(TabState& state, QString const& address)
{
    auto* tab = state.tab.data();
    auto* layout = tab ? qobject_cast<QBoxLayout*>(tab->layout()) : nullptr;
    auto kind = kind_of_address(address);
    if (!layout || !kind.has_value())
        return;
    dismiss_bar(state);

    auto message = *kind == Kind::Theme ? QString("This page is a theme file. Review it to install it for the sites it names.")
                                        : QString("This page is a user script. Review it to install it for the sites it names.");
    Vector<Ladybird::NotificationBar::Button> buttons;
    buttons.append({ .label = "Review", .on_click = [this] { install_current_page(); } });
    state.bar = new Ladybird::NotificationBar(*tab, message, AK::move(buttons), [this, tab = QPointer(tab)] {
        if (auto* state = tab ? state_for(tab.data()) : nullptr)
            dismiss_bar(*state);
    });
    state.bar->set_icon(Ladybird::ChromeIcon::SiteSettings);
    layout->insertWidget(0, state.bar);
    state.bar->show();
}

void SiteCustomizationsModule::install_current_page()
{
    auto* tab = current_web_tab();
    if (!tab)
        return;
    auto address = to_std(tab->url().to_byte_string());
    fetch_text(address, [this, address, window = QPointer(&m_window)](bool ok, std::string text) {
        if (!window)
            return;
        set_pending(Pending { .source = ok ? AK::move(text) : std::string {}, .address = address, .error = ok ? std::string {} : AK::move(text) });
        open_page({});
    });
}

void SiteCustomizationsModule::open_page(Optional<Draft> draft)
{
    auto has_draft = draft.has_value();
    if (draft.has_value())
        draft->is_private = m_window.is_private() == WebView::IsPrivate::Yes;
    set_draft(AK::move(draft));
    // An open Themes and Scripts tab of this window is shown and told what changed, rather than a second one opened.
    // NB: Not for a new file, which gets a page of its own, so the file being edited in the open one is not lost.
    auto page = URL::URL::about("customizations"_string);
    for (int index = 0; index < m_window.tab_count() && !has_draft; ++index) {
        auto* tab = m_window.tab_at(index);
        if (!tab || !tab->is_loaded() || tab->url().scheme() != "about"sv || tab->url().serialize() != page.serialize())
            continue;
        m_window.tab_widget().set_current_tab(tab);
        SiteCustomizationsPage::refresh_open_pages();
        return;
    }
    m_window.new_tab_from_url(page, Web::HTML::ActivateTab::Yes, Ladybird::BrowserWindow::TabLocation::after_current_tab());
}

}
