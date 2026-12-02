/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibWeb/Superbird/SiteCustomizationState.h>
#include <LibWebView/Application.h>
#include <UI/Qt/HubConnection.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/NotificationBar.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Core/ActiveWindowModule.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsFetch.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModule.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsPage.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsPopover.h>
#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsStore.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WindowToolbar.h>

#include <QAction>
#include <QBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QTimer>
#include <QToolButton>

namespace Superbird {

using namespace SiteCustomizations;
namespace Sc = Web::Superbird::SiteCustomization;

static constexpr StringView OPEN_ACTION_ID = "site_customizations.open"sv;
static constexpr StringView POPUP_ACTION_ID = "site_customizations.popup"sv;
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

// A paintbrush, drawn on a 16-point grid and leaning to the right: its handle, the band that holds the bristles, and the
// bristles, filled with the accent while a theme or script runs on the page.
static QIcon create_brush_icon(QColor color, Optional<QColor> fill, int size)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pixmap(size * scale, size * scale);
        pixmap.setDevicePixelRatio(scale);
        pixmap.fill(Qt::transparent);
        QPainter painter(&pixmap);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.scale(size / 16.0, size / 16.0);
        painter.translate(8.0, 8.0);
        painter.rotate(40.0);
        painter.setPen(QPen(color, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));

        painter.setBrush(Qt::NoBrush);
        painter.drawRoundedRect(QRectF(-1.2, -8.2, 2.4, 7.0), 1.2, 1.2);
        painter.drawRect(QRectF(-2.0, -1.2, 4.0, 2.4));

        QPainterPath bristles;
        bristles.moveTo(-2.0, 1.2);
        bristles.lineTo(2.0, 1.2);
        bristles.cubicTo(2.4, 3.8, 1.4, 6.0, 0.0, 7.6);
        bristles.cubicTo(-1.4, 6.0, -2.4, 3.8, -2.0, 1.2);
        bristles.closeSubpath();
        if (fill.has_value()) {
            painter.setPen(QPen(*fill, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.setBrush(*fill);
        }
        painter.drawPath(bristles);
        painter.end();
        icon.addPixmap(pixmap);
    }
    return icon;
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
        .id = POPUP_ACTION_ID,
        .module_id = MODULE_ID,
        .title = "Show Themes and Scripts for This Site"sv,
        .category = ACTION_CATEGORY,
        .is_available = [] { return ModuleRegistry::the().is_enabled(MODULE_ID) && active_module(); },
        .trigger = [] {
            if (auto* module = active_module())
                module->open_popover();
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
    // The button on the toolbar, like an extension's, opens the popup for the current page.
    // NB: The button is made with the window and stays for its life, only hiding while the module is off, so that turning
    //     it off and on again keeps its place among the other module buttons.
    m_toolbar_action = new QAction("Themes and Scripts", &m_window);
    m_toolbar_action->setCheckable(true);
    QObject::connect(m_toolbar_action, &QAction::triggered, &m_window, [this] {
        if (m_popover && m_popover->isVisible()) {
            m_popover->close();
            return;
        }
        // NB: The button only stays checked while the popup is open, which showing it sees to.
        m_toolbar_action->setChecked(false);
        open_popover();
    });
    m_toolbar_action->setVisible(is_enabled());
    m_toolbar_button = &m_window.toolbar().add_module_button(*m_toolbar_action);

    // A change from anywhere, here, about:customizations or an AI app, shows on the button and in the open popup.
    m_store_observer_id = Store::the().add_observer([this] {
        update_toolbar_button();
        refresh_popover();
    });

    if (is_enabled())
        install();
    update_toolbar_button();
}

SiteCustomizationsModule::~SiteCustomizationsModule()
{
    Store::the().remove_observer(m_store_observer_id);
    uninstall();
    // NB: The popup, the button and its action go right away: a deferred delete from a settings change would wait for an
    //     event loop level that never comes. The button goes first, so that it never shows an action that is gone.
    delete m_popover.data();
    delete m_toolbar_button.data();
    delete m_toolbar_action.data();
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
        if (m_popover)
            m_popover->close();
    }
    publish();
    update_toolbar_button();
}

void SiteCustomizationsModule::on_settings_changed()
{
    publish();
    update_toolbar_button();
    refresh_popover();
}

void SiteCustomizationsModule::on_chrome_style_changed()
{
    update_toolbar_button();
    if (m_popover)
        m_popover->update_chrome_style(m_window.palette());
    refresh_popover();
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
            if (tab.data() == m_window.current_tab()) {
                update_toolbar_button();
                refresh_popover();
            }
        },
        .on_load_finish = [this, tab = QPointer(tab)](URL::URL const&) {
            if (!tab)
                return;
            if (auto* state = state_for(tab.data()))
                page_finished_loading(*state);
        },
    });

    if (tab == m_window.current_tab())
        update_toolbar_button();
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
    update_toolbar_button();
    refresh_popover();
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
    if (tab == m_window.current_tab()) {
        update_toolbar_button();
        refresh_popover();
    }
    auto address = qstring_from_ak_string(tab->url().to_byte_string());
    if (is_web_page(tab->url()) && kind_of_address(address).has_value())
        offer_install(state, address);
}

void SiteCustomizationsModule::update_toolbar_button()
{
    if (!m_toolbar_action)
        return;
    auto enabled = is_enabled();
    m_toolbar_action->setVisible(enabled);
    if (m_toolbar_button)
        m_toolbar_button->setVisible(enabled);

    auto running = std::vector<Item const*> {};
    if (auto* tab = current_web_tab(); tab && enabled) {
        auto text = tab->url().to_byte_string();
        auto audience = m_window.is_private() == WebView::IsPrivate::Yes ? Audience::Private : Audience::Normal;
        running = Store::the().model().active_for(std::string_view { text.characters(), text.length() }, audience, WindowHost::module_option_is_on(MODULE_ID, PRIVATE_THEMES_OPTION));
    }

    auto const& chrome = Ladybird::Theme::chrome(m_window);
    auto fill = running.empty() ? Optional<QColor> {} : Optional<QColor> { Ladybird::Theme::accent() };
    m_toolbar_action->setIcon(create_brush_icon(chrome.icon, fill, Ladybird::TOOLBAR_ICON_SIZE));

    auto themes = 0, scripts = 0;
    for (auto const* item : running)
        (item->kind == Kind::Theme ? themes : scripts)++;
    QStringList parts;
    if (themes)
        parts << QString("%1 theme%2").arg(themes).arg(themes == 1 ? "" : "s");
    if (scripts)
        parts << QString("%1 script%2").arg(scripts).arg(scripts == 1 ? "" : "s");
    auto tip = parts.isEmpty() ? QStringLiteral("Themes and Scripts") : QString("Themes and Scripts (%1 running)").arg(parts.join(" and "));
    m_toolbar_action->setText(tip);
    if (auto shortcut = WindowHost::shortcut_text(POPUP_ACTION_ID); !shortcut.isEmpty())
        tip += QString(" (%1)").arg(shortcut);
    m_toolbar_action->setToolTip(tip);
}

void SiteCustomizationsModule::refresh_popover()
{
    if (!m_popover || !m_popover->isVisible())
        return;
    if (!is_enabled()) {
        m_popover->close();
        return;
    }
    fill_popover();
}

void SiteCustomizationsModule::fill_popover()
{
    auto* tab = m_window.current_tab();
    auto* web_tab = current_web_tab();
    m_popover->set_site(SiteCustomizationsSite {
        .url = web_tab ? to_std(web_tab->url().to_byte_string()) : std::string {},
        .host = web_tab ? qstring_from_ak_string(web_tab->url().serialized_host()) : QString {},
        .favicon = tab ? tab->favicon() : QIcon {},
        .is_private = m_window.is_private() == WebView::IsPrivate::Yes,
        .themes_in_private_windows = WindowHost::module_option_is_on(MODULE_ID, PRIVATE_THEMES_OPTION),
    });
}

void SiteCustomizationsModule::open_popover()
{
    if (!is_enabled())
        return;
    if (!m_popover) {
        m_popover = new SiteCustomizationsPopover(&m_window);
        m_popover->on_visibility_change = [this](bool visible) {
            if (m_toolbar_action)
                m_toolbar_action->setChecked(visible);
        };
        m_popover->on_set_enabled = [this](int64_t id, bool enabled) {
            auto const* item = Store::the().model().find(id);
            auto is_script = item && item->kind == Kind::Script;
            Store::the().set_enabled(id, enabled);
            // NB: A theme comes and goes at once, but a script already ran in the page, so the page is loaded again for
            //     the change to show, as content blocking does when it is switched for a site.
            if (auto* tab = current_web_tab(); tab && is_script && m_window.is_private() == WebView::IsPrivate::No)
                tab->view().reload();
        };
        m_popover->on_edit = [this](int64_t id) {
            open_page(Draft { .is_script = false, .site = {}, .item = id, .is_private = false });
        };
        m_popover->on_new = [](bool is_script) { start_draft(is_script); };
        m_popover->on_manage = [this] { open_page({}); };
    }
    m_popover->update_chrome_style(m_window.palette());
    fill_popover();
    // The popup hangs from the button, or from the address field while the button is out of sight.
    auto place = [this] {
        if (m_toolbar_button && m_toolbar_button->isVisible())
            m_window.toolbar().move_popover_to_button(*m_popover, *m_toolbar_button);
        else if (auto* tab = m_window.current_tab())
            Ladybird::move_popover_below(*m_popover, tab->location_edit(), Ladybird::PopoverAlignment::Trailing);
    };
    place();
    m_popover->show();
    // NB: The card is only measured for its rows once it is shown, so it is placed again at the size it took.
    place();
    m_popover->raise();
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
