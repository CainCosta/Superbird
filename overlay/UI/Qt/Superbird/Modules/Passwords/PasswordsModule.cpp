/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <LibURL/Parser.h>
#include <UI/Qt/Actions.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Icon.h>
#include <UI/Qt/Menu.h>
#include <UI/Qt/Popover.h>
#include <UI/Qt/StringUtils.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/BitwardenCrypto.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordGenerator.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/Totp.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/UriMatcher.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasswordManagerService.h>
#include <UI/Qt/Superbird/Modules/Passwords/PasswordsModule.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/InlineAutofillPopover.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/PasswordPopover.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/ProviderSetupDialog.h>
#include <UI/Qt/Tab.h>
#include <UI/Qt/Theme.h>
#include <UI/Qt/WindowToolbar.h>

#include <QAction>
#include <QApplication>
#include <QIcon>
#include <QTimer>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QTimer>
#include <QToolButton>

#include <chrono>
#include <memory>

namespace Superbird {

namespace {

constexpr StringView OPT_PROVIDER_BITWARDEN = "provider_bitwarden"sv;
constexpr StringView OPT_PROVIDER_LOCAL_VAULT = "provider_local_vault"sv;
constexpr StringView OPT_PROVIDER_ONEPASSWORD = "provider_onepassword"sv;
constexpr StringView OPT_AUTO_LOCK_TIMEOUT = "auto_lock_timeout"sv;
constexpr StringView OPT_INLINE_DROPDOWN = "inline_dropdown"sv;
constexpr StringView OPT_SAVE_PROMPTS = "save_prompts"sv;
constexpr StringView OPT_PRIVATE_AUTOFILL = "private_window_autofill"sv;
constexpr StringView OPT_SAVE_TARGET = "save_target"sv;
constexpr StringView OPT_BITWARDEN_PASSKEYS = "bitwarden_passkeys"sv;
constexpr StringView OPT_BITWARDEN_PASSKEYS_SAVE = "bitwarden_passkeys_save"sv;

constexpr Array<ModuleChoice, 6> AUTO_LOCK_CHOICES { {
    { .value = "5m"sv, .label = "5 minutes"sv },
    { .value = "15m"sv, .label = "15 minutes"sv },
    { .value = "60m"sv, .label = "1 hour"sv },
    { .value = "4h"sv, .label = "4 hours"sv },
    { .value = "24h"sv, .label = "1 day"sv },
    { .value = "never"sv, .label = "On quit"sv },
} };

constexpr Array<ModuleChoice, 4> SAVE_TARGET_CHOICES { {
    { .value = "auto"sv, .label = "The one in use"sv },
    { .value = "local_vault"sv, .label = "Local Vault"sv },
    { .value = "bitwarden"sv, .label = "Bitwarden"sv },
    { .value = "onepassword"sv, .label = "1Password"sv },
} };

// How long a save waits for the user to unlock the vault it goes to.
constexpr int UNLOCK_WAIT_MS = 3 * 60 * 1000;

constexpr Array<ModuleOption, 10> OPTIONS { {
    { .id = OPT_PROVIDER_BITWARDEN, .label = "Bitwarden / Vaultwarden"sv, .description = "Native zero-knowledge client for Bitwarden Cloud (US/EU) and self-hosted Vaultwarden."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_PROVIDER_LOCAL_VAULT, .label = "Built-in Local Vault"sv, .description = "Encrypted local vault in Passwords.db with Argon2id + AES-256-GCM and CSV import/export."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_PROVIDER_ONEPASSWORD, .label = "1Password (CLI v2)"sv, .description = "Connect to the running 1Password desktop app through its official command-line tool (op)."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_AUTO_LOCK_TIMEOUT, .label = "Auto-lock vaults after"sv, .description = "Lock unlocked vaults and cleanse keys from memory after this long without using the browser."sv, .kind = ModuleOption::Kind::Choice, .default_value = "15m"sv, .choices = AUTO_LOCK_CHOICES.span() },
    { .id = OPT_INLINE_DROPDOWN, .label = "Show inline autofill dropdown"sv, .description = "Anchor a matching logins menu below focused username, password, and OTP fields."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_SAVE_PROMPTS, .label = "Offer to save and update logins"sv, .description = "After you sign in, show a bar to save a new login or update a changed password (never in private windows)."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_SAVE_TARGET, .label = "Save new logins to"sv, .description = "\"The one in use\" picks the password manager you're signed in to, preferring one that already has a login for the site. A locked one asks you to unlock it when you save."sv, .kind = ModuleOption::Kind::Choice, .default_value = "auto"sv, .choices = SAVE_TARGET_CHOICES.span() },
    { .id = OPT_PRIVATE_AUTOFILL, .label = "Allow autofill in private windows"sv, .description = "Off by default. Private windows never offer to save passwords."sv, .kind = ModuleOption::Kind::Switch, .default_value = "false"sv },
    { .id = OPT_BITWARDEN_PASSKEYS, .label = "Use passkeys from Bitwarden"sv, .description = "Sign in with the passkeys in your unlocked Bitwarden vault. Touch ID or your Mac password still confirms each sign-in."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
    { .id = OPT_BITWARDEN_PASSKEYS_SAVE, .label = "Save new passkeys to Bitwarden"sv, .description = "Copy each passkey you create to your unlocked Bitwarden vault, so it syncs to your other devices. It stays on this Mac if Bitwarden can't take it."sv, .kind = ModuleOption::Kind::Switch, .default_value = "true"sv },
} };

constexpr Array<ModuleShortcut, 7> SHORTCUTS { {
    { .command_id = "passwords.autofill"sv, .title = "Autofill login"sv, .default_shortcut = "Ctrl+Shift+L"sv },
    { .command_id = "passwords.open"sv, .title = "Open Password Manager"sv },
    { .command_id = "passwords.search"sv, .title = "Search passwords"sv },
    { .command_id = "passwords.copy_totp"sv, .title = "Copy TOTP for current site"sv },
    { .command_id = "passwords.generate"sv, .title = "Generate strong password"sv },
    { .command_id = "passwords.sync"sv, .title = "Sync vaults"sv },
    { .command_id = "passwords.lock"sv, .title = "Lock all vaults"sv },
} };

QIcon create_key_icon(QColor color, bool show_match_dot, QColor accent, int size = 16)
{
    QIcon icon;
    for (int scale = 1; scale <= 3; ++scale) {
        QPixmap pm(size * scale, size * scale);
        pm.setDevicePixelRatio(scale);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing, true);
        // NB: The key is drawn on a 16-point grid, scaled to the size asked for.
        p.scale(size / 16.0, size / 16.0);

        QPen pen(color, 1.5, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        // Key head (ring)
        p.drawEllipse(QPointF(5.5, 8.0), 3.0, 3.0);
        // Key shaft + teeth
        p.drawLine(QPointF(8.5, 8.0), QPointF(14.0, 8.0));
        p.drawLine(QPointF(11.5, 8.0), QPointF(11.5, 10.5));
        p.drawLine(QPointF(13.8, 8.0), QPointF(13.8, 10.2));

        if (show_match_dot) {
            p.setPen(Qt::NoPen);
            p.setBrush(accent);
            p.drawEllipse(QPointF(13.0, 3.2), 2.3, 2.3);
        }
        p.end();
        icon.addPixmap(pm);
    }
    return icon;
}

std::string url_to_std_string(URL::URL const& url)
{
    auto bs = url.to_byte_string();
    return std::string(bs.characters(), bs.length());
}

std::string origin_to_url_string(URL::Origin const& origin)
{
    auto s = origin.serialize();
    auto sv = s.bytes_as_string_view();
    return std::string(sv.characters_without_null_termination(), sv.length());
}

Utf16String to_utf16(std::string_view s)
{
    return Utf16String::from_utf8(StringView { s.data(), s.size() });
}

int64_t now_epoch_seconds()
{
    return std::chrono::duration_cast<std::chrono::seconds>(
        std::chrono::system_clock::now().time_since_epoch())
        .count();
}

QString provider_display_name(Passwords::ProviderKind kind)
{
    auto name = Passwords::provider_kind_name(kind);
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

class ActiveWindowPasswordsHandler final : public PasswordsCommandHandler {
public:
    virtual bool can_run(PasswordsCommand command) const override
    {
        auto* module = active_module();
        return module && module->can_run(command);
    }

    virtual void run(PasswordsCommand command) override
    {
        if (auto* module = active_module())
            module->run(command);
    }

private:
    static PasswordsModule* active_module()
    {
        auto* window = Ladybird::Application::the().active_window_if_any();
        if (!window)
            return nullptr;
        return static_cast<PasswordsModule*>(window->superbird().module(PASSWORDS_MODULE_ID));
    }
};

} // namespace

ModuleInfo PasswordsModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Passwords"sv,
        .description = "Multi-provider password manager with Native Bitwarden/Vaultwarden, Built-in Local Vault, and 1Password CLI autofill."sv,
        .enabled_by_default = true,
        .options = OPTIONS.span(),
        .shortcuts = SHORTCUTS.span(),
    };
}

void PasswordsModule::register_actions(ModuleRegistry& registry)
{
    static ActiveWindowPasswordsHandler handler;
    register_passwords_actions(registry, handler);
}

PasswordsModule::PasswordsModule(Ladybird::BrowserWindow& window)
    : m_window(window)
{
    if (is_enabled())
        install();
}

PasswordsModule::~PasswordsModule()
{
    uninstall();
}

bool PasswordsModule::is_enabled() const
{
    return ModuleRegistry::the().is_enabled(MODULE_ID);
}

bool PasswordsModule::is_autofill_allowed() const
{
    if (!is_enabled())
        return false;
    if (m_window.is_private() == WebView::IsPrivate::Yes)
        return WindowHost::module_option_is_on(MODULE_ID, OPT_PRIVATE_AUTOFILL);
    return true;
}

void PasswordsModule::install()
{
    // The key button sits on the toolbar, just before the feedback button, and opens the popover for the current tab.
    // NB: Only one per window, however often the module is switched on.
    remove_toolbar_button();
    m_toolbar_action = new QAction(&m_window);
    m_toolbar_action->setCheckable(true);
    QObject::connect(m_toolbar_action, &QAction::triggered, &m_window, [this] {
        if (m_popover && m_popover->isVisible()) {
            m_popover->close();
            return;
        }
        // NB: The button only stays checked while the popover is open, which showing it sees to.
        m_toolbar_action->setChecked(false);
        if (auto* tab = m_window.current_tab())
            open_popover(*tab);
    });
    m_toolbar_button = &m_window.toolbar().add_module_button(*m_toolbar_action);
    update_toolbar_action();

    m_service_connection = QObject::connect(
        &Passwords::PasswordManagerService::the(),
        &Passwords::PasswordManagerService::stateChanged,
        &m_window,
        [this] { update_all_actions(); });

    for (int i = 0; i < m_window.tab_count(); ++i) {
        if (auto* tab = m_window.tab_at(i))
            attach(*tab);
    }
}

void PasswordsModule::remove_toolbar_button()
{
    // NB: The button goes first, so that it never shows an action that is gone.
    delete m_toolbar_button.data();
    delete m_toolbar_action.data();
}

void PasswordsModule::uninstall()
{
    QObject::disconnect(m_service_connection);
    hide_inline_popover();
    if (m_popover) {
        m_popover->hide();
        m_popover->deleteLater();
        m_popover = nullptr;
    }
    remove_toolbar_button();

    Vector<Ladybird::Tab*> tabs;
    for (auto const& it : m_tabs)
        tabs.append(it.key);
    for (auto* tab : tabs)
        detach(*tab);
}

void PasswordsModule::on_enabled_changed(bool enabled)
{
    // NB: The passkeys of a vault stop (or start) being offered with the module.
    Passwords::PasswordManagerService::the().refresh_settings();
    if (enabled)
        install();
    else
        uninstall();
}

void PasswordsModule::on_settings_changed()
{
    if (!is_enabled())
        return;
    Passwords::PasswordManagerService::the().refresh_settings();
    if (!WindowHost::module_option_is_on(MODULE_ID, OPT_INLINE_DROPDOWN))
        hide_inline_popover();
    update_all_actions();
}

void PasswordsModule::on_chrome_style_changed()
{
    if (m_popover)
        m_popover->update_chrome_style();
    if (m_inline_popover)
        m_inline_popover->update_chrome_style();
    if (m_setup_dialog)
        m_setup_dialog->update_chrome_style();
    update_all_actions();
}

PasswordsModule::TabState* PasswordsModule::state_for(Ladybird::Tab* tab)
{
    auto it = m_tabs.find(tab);
    return it == m_tabs.end() ? nullptr : it->value.ptr();
}

PasswordsModule::TabState const* PasswordsModule::state_for(Ladybird::Tab* tab) const
{
    auto it = m_tabs.find(tab);
    return it == m_tabs.end() ? nullptr : it->value.ptr();
}

void PasswordsModule::attach(Ladybird::Tab& tab)
{
    if (!is_enabled() || m_tabs.contains(&tab))
        return;
    auto state = make<TabState>();
    state->tab = &tab;
    auto& ref = *state;
    m_tabs.set(&tab, move(state));

    if (tab.is_loaded()) {
        attach_view(ref);
    } else {
        ref.loaded_connection = QObject::connect(&tab, &Ladybird::Tab::loaded, &m_window, [this, tab_ptr = QPointer(&tab)] {
            if (!tab_ptr)
                return;
            if (auto* st = state_for(tab_ptr.data()); st && !st->view_is_attached)
                attach_view(*st);
        });
    }
}

void PasswordsModule::attach_view(TabState& state)
{
    auto* tab = state.tab.data();
    if (!tab || !tab->is_loaded())
        return;

    state.view_is_attached = true;

    state.navigation_listener_id = tab->view().add_navigation_listener({
        .on_load_start = [this, tab_ptr = QPointer(tab)](URL::URL const& url) {
            if (!tab_ptr)
                return;
            if (finish_duo_in(*tab_ptr, url))
                return;
            hide_inline_popover();
            if (auto* st = state_for(tab_ptr.data())) {
                auto incoming = url.origin();
                st->outgoing_origins.clear();
                for (auto const& origin : { st->committed_origin, st->last_field_origin }) {
                    if (origin.has_value() && !origin->is_same_origin(incoming)
                        && !st->outgoing_origins.contains_slow(*origin))
                        st->outgoing_origins.append(*origin);
                }
                st->dismissed_field.clear();
                st->focused_field_kind = Passwords::AutofillFieldKind::None;
                st->focused_frame_origin.clear();
                st->focused_input_rect.clear();
                update_action(*st);
            }
        },
        .on_load_finish = [this, tab_ptr = QPointer(tab)](URL::URL const& url) {
            if (!tab_ptr)
                return;
            if (finish_duo_in(*tab_ptr, url))
                return;
            if (auto* st = state_for(tab_ptr.data())) {
                st->committed_origin = url.origin();
                st->last_field_origin.clear();
                st->outgoing_origins.clear();
                update_action(*st);
            }
        },
    });

    tab->view().on_autofill_focused_field_change = [this, tab_ptr = QPointer(tab)](
                                                       Web::HTML::CrossProcessId frame_id,
                                                       Optional<URL::Origin> const& frame_origin,
                                                       u8 field_kind,
                                                       Optional<Web::DevicePixelRect> const& input_rect,
                                                       bool has_username,
                                                       bool has_password) {
        if (tab_ptr && is_enabled())
            handle_focused_field_changed(*tab_ptr, frame_id, frame_origin, field_kind, input_rect, has_username, has_password);
    };

    tab->view().on_submit_credentials = [this, tab_ptr = QPointer(tab)](
                                            URL::Origin const& origin,
                                            Utf16String const& username,
                                            Utf16String const& password) {
        if (tab_ptr && is_enabled())
            handle_submitted_credentials(*tab_ptr, origin, username, password);
    };

    update_action(state);
}

void PasswordsModule::detach(Ladybird::Tab& tab)
{
    auto state = m_tabs.take(&tab);
    if (!state.has_value())
        return;
    auto& st = **state;
    QObject::disconnect(st.loaded_connection);
    if (st.save_bar)
        st.save_bar->dismiss();
    if (st.unlock_wait)
        st.unlock_wait->finish(false);
    if (tab.is_loaded()) {
        if (st.navigation_listener_id.has_value())
            tab.view().remove_navigation_listener(*st.navigation_listener_id);
        tab.view().on_autofill_focused_field_change = nullptr;
        tab.view().on_submit_credentials = nullptr;
    }
}

void PasswordsModule::on_tab_added(Ladybird::Tab& tab)
{
    attach(tab);
}

void PasswordsModule::on_tab_removed(Ladybird::Tab& tab)
{
    detach(tab);
}

void PasswordsModule::on_tab_replaced(Ladybird::Tab const& old_tab, Ladybird::Tab& new_tab)
{
    detach(const_cast<Ladybird::Tab&>(old_tab));
    attach(new_tab);
}

void PasswordsModule::on_active_tab_changed(Ladybird::Tab*)
{
    hide_inline_popover();
    update_toolbar_action();
}

// The toolbar's key button shows the state of the current tab's page: muted while every vault is locked, and in the
// accent color with a dot when the page has logins.
void PasswordsModule::update_action(TabState& state)
{
    if (state.tab == m_window.current_tab())
        update_toolbar_action();
}

void PasswordsModule::update_all_actions()
{
    update_toolbar_action();
}

void PasswordsModule::update_toolbar_action()
{
    if (!m_toolbar_action)
        return;

    auto& svc = Passwords::PasswordManagerService::the();
    bool unlocked = svc.any_provider_unlocked();
    std::vector<Passwords::CredentialSummary> matches;
    if (auto* tab = m_window.current_tab(); tab && tab->is_loaded() && unlocked && is_autofill_allowed()) {
        auto url_str = url_to_std_string(tab->url());
        if (Passwords::UriMatcher::is_autofillable_url(url_str))
            matches = svc.match_for_url(url_str);
    }

    auto const& chrome = Ladybird::Theme::chrome(m_window);
    auto accent = Ladybird::Theme::accent();
    QColor icon_color = unlocked ? (matches.empty() ? chrome.icon : accent) : chrome.muted;
    m_toolbar_action->setIcon(create_key_icon(icon_color, !matches.empty(), accent, Ladybird::TOOLBAR_ICON_SIZE));

    auto shortcut = WindowHost::shortcut_text("passwords.autofill"sv);
    QString tip = !unlocked ? "Passwords (Locked)"
        : matches.empty()   ? "Passwords"
                            : QString("Passwords (%1 match%2)").arg(matches.size()).arg(matches.size() == 1 ? "" : "es");
    m_toolbar_action->setText(tip);
    if (!shortcut.isEmpty())
        tip += QString(" (%1)").arg(shortcut);
    m_toolbar_action->setToolTip(tip);
}

void PasswordsModule::hide_inline_popover()
{
    if (m_inline_popover)
        m_inline_popover->hide();
}

void PasswordsModule::handle_focused_field_changed(
    Ladybird::Tab& tab,
    Web::HTML::CrossProcessId frame_id,
    Optional<URL::Origin> const& frame_origin,
    u8 field_kind_raw,
    Optional<Web::DevicePixelRect> const& input_rect,
    bool has_username,
    bool has_password)
{
    auto* state = state_for(&tab);
    if (!state)
        return;

    // While a navigation is pending, a report from the outgoing page's origins is most likely its old field, focused
    // again when the view took focus back from the address bar.
    if (!state->outgoing_origins.is_empty()
        && (!frame_origin.has_value() || state->outgoing_origins.contains_slow(*frame_origin))) {
        hide_inline_popover();
        return;
    }

    auto kind = static_cast<Passwords::AutofillFieldKind>(field_kind_raw);
    if (kind != Passwords::AutofillFieldKind::None && frame_origin.has_value())
        state->last_field_origin = frame_origin;
    state->focused_frame_id = frame_id;
    state->focused_frame_origin = frame_origin;
    state->focused_field_kind = kind;
    state->focused_input_rect = input_rect;
    state->focused_has_username = has_username;
    state->focused_has_password = has_password;

    Optional<TabState::DismissedField> field;
    if (kind != Passwords::AutofillFieldKind::None && input_rect.has_value())
        field = TabState::DismissedField { frame_id, kind, input_rect->x().value(), input_rect->y().value(), input_rect->width().value() };
    if (state->dismissed_field.has_value() && state->dismissed_field == field) {
        hide_inline_popover();
        return;
    }
    state->dismissed_field.clear();

    // The page keeps reporting its focused field after the view itself lost focus, such as to the address field, and
    // the dropdown only belongs to a page the user is typing into.
    auto* focus_widget = QApplication::focusWidget();
    bool view_has_focus = focus_widget && (focus_widget == &tab.view() || tab.view().isAncestorOf(focus_widget));

    if (&tab != m_window.current_tab()
        || !view_has_focus
        || !is_autofill_allowed()
        || !WindowHost::module_option_is_on(MODULE_ID, OPT_INLINE_DROPDOWN)
        || kind == Passwords::AutofillFieldKind::None
        || !frame_origin.has_value()
        || !input_rect.has_value()) {
        hide_inline_popover();
        return;
    }

    auto origin_url = origin_to_url_string(*frame_origin);
    if (!Passwords::UriMatcher::is_autofillable_url(origin_url)) {
        hide_inline_popover();
        return;
    }

    auto& svc = Passwords::PasswordManagerService::the();
    auto matches = svc.match_for_url(origin_url);
    bool offer_gen = (kind == Passwords::AutofillFieldKind::NewPassword);
    bool locked = !svc.any_provider_unlocked() && svc.any_provider_configured();

    if (matches.empty() && !offer_gen && !locked) {
        hide_inline_popover();
        return;
    }

    if (!m_inline_popover) {
        m_inline_popover = new Passwords::InlineAutofillPopover(&m_window);
        m_inline_popover->on_dismissed_by_user = [this] {
            auto* current = m_window.current_tab();
            auto* current_state = current ? state_for(current) : nullptr;
            if (!current_state || current_state->focused_field_kind == Passwords::AutofillFieldKind::None || !current_state->focused_input_rect.has_value())
                return;
            auto const& rect = *current_state->focused_input_rect;
            current_state->dismissed_field = TabState::DismissedField {
                current_state->focused_frame_id, current_state->focused_field_kind, rect.x().value(), rect.y().value(), rect.width().value()
            };
        };
        m_inline_popover->on_pick_credential = [this](Passwords::CredentialSummary const& cred) {
            if (auto* current = m_window.current_tab())
                fill_credential(*current, cred);
        };
        m_inline_popover->on_request_unlock = [this] {
            hide_inline_popover();
            // With Touch ID set up, unlock right here; the dropdown comes back on the next focus.
            if (unlock_with_biometrics([this](bool ok) {
                    if (!ok) {
                        if (auto* current = m_window.current_tab())
                            open_popover(*current);
                    }
                }))
                return;
            if (auto* current = m_window.current_tab())
                open_popover(*current);
        };
        m_inline_popover->on_request_generate_password = [this] {
            if (auto* current = m_window.current_tab()) {
                auto generated = Passwords::PasswordGenerator::generate_password();
                fill_focused_value(*current, generated);
                Passwords::PasswordManagerService::the().copy_secret_to_clipboard(generated);
                Passwords::cleanse_string(generated);
            }
        };
    }

    double dpr = tab.view().device_pixel_ratio();
    if (dpr <= 0.0)
        dpr = 1.0;
    QPoint local_bottom_left(
        static_cast<int>(input_rect->x().value() / dpr),
        static_cast<int>((input_rect->y().value() + input_rect->height().value()) / dpr));
    int field_width = static_cast<int>(input_rect->width().value() / dpr);
    QPoint global_anchor = tab.view().mapToGlobal(local_bottom_left);

    m_inline_popover->set_key_target(&tab.view());
    m_inline_popover->show_credentials(global_anchor, field_width, matches, locked, offer_gen);
}

void PasswordsModule::handle_submitted_credentials(
    Ladybird::Tab& tab,
    URL::Origin const& origin,
    Utf16String const& username_u16,
    Utf16String const& password_u16)
{
    // Non-negotiable security invariant: NEVER prompt to save credentials in private windows.
    if (m_window.is_private() == WebView::IsPrivate::Yes)
        return;
    if (!is_enabled() || !WindowHost::module_option_is_on(MODULE_ID, OPT_SAVE_PROMPTS))
        return;

    auto origin_url = origin_to_url_string(origin);
    if (!Passwords::UriMatcher::is_autofillable_url(origin_url))
        return;

    auto parsed_url = Passwords::UriMatcher::parse_url(origin_url);
    if (!parsed_url)
        return;

    auto& svc = Passwords::PasswordManagerService::the();
    if (svc.is_never_save_host(parsed_url->host))
        return;

    auto* st = state_for(&tab);
    if (!st)
        return;

    auto user_utf8 = username_u16.to_utf8();
    auto pass_utf8 = password_u16.to_utf8();
    PendingLogin login;
    login.host = parsed_url->host;
    login.origin_url = origin_url;
    login.username.assign(user_utf8.bytes_as_string_view().characters_without_null_termination(), user_utf8.bytes_as_string_view().length());
    login.password.assign(pass_utf8.bytes_as_string_view().characters_without_null_termination(), pass_utf8.bytes_as_string_view().length());

    auto now = now_epoch_seconds();

    // The username step of a two-step sign-in. Keep the name for the password step that follows.
    if (login.password.empty()) {
        st->sign_in_memory.remember_username(login.host, login.username, now);
        return;
    }
    if (login.username.empty()) {
        if (auto remembered = st->sign_in_memory.username_for(login.host, now); remembered.has_value())
            login.username = *remembered;
    }

    if (st->sign_in_memory.is_repeat(login.host, login.username, login.password, now)) {
        Passwords::cleanse_string(login.password);
        return;
    }

    offer_to_save(tab, std::move(login));
}

std::vector<Passwords::SaveTarget> PasswordsModule::save_targets_for(std::string const& origin_url) const
{
    auto& svc = Passwords::PasswordManagerService::the();
    std::vector<Passwords::SaveProviderSnapshot> snapshots;
    for (auto* p : svc.enabled_providers()) {
        Passwords::SaveProviderSnapshot snapshot;
        snapshot.kind = p->kind();
        snapshot.state = p->status();
        snapshot.can_create = p->capabilities().can_create;
        snapshot.has_site_login = snapshot.state == Passwords::ProviderState::Unlocked && !p->match_for_url(origin_url).empty();
        snapshots.push_back(snapshot);
    }
    auto option = WindowHost::module_option(MODULE_ID, OPT_SAVE_TARGET);
    auto option_view = option.bytes_as_string_view();
    auto preference = Passwords::parse_save_target_preference(
        std::string_view { option_view.characters_without_null_termination(), option_view.length() });
    return Passwords::save_targets(preference, snapshots);
}

Passwords::SaveCredentialBar* PasswordsModule::save_bar_for(Ladybird::Tab& tab)
{
    auto* st = state_for(&tab);
    if (!st)
        return nullptr;
    if (!st->save_bar)
        st->save_bar = make<Passwords::SaveCredentialBar>();
    return st->save_bar.ptr();
}

void PasswordsModule::offer_to_save(Ladybird::Tab& tab, PendingLogin login)
{
    auto targets = save_targets_for(login.origin_url);
    if (targets.empty()) {
        Passwords::cleanse_string(login.password);
        return;
    }

    auto show_save_bar = [this, targets](Ladybird::Tab& tab, PendingLogin const& login) {
        auto* bar = save_bar_for(tab);
        if (!bar)
            return;
        bar->show_save_prompt(
            tab,
            login.host,
            login.username,
            targets,
            [this, tab_ptr = QPointer(&tab), login](Passwords::ProviderKind chosen) {
                if (tab_ptr)
                    save_login(*tab_ptr, login, chosen);
            },
            [host = login.host]() {
                Passwords::PasswordManagerService::the().add_never_save_host(host);
            },
            [] {});
    };

    // Only open vaults can say whether they already have this login. With every vault locked this is a new login,
    // and once the user unlocks one to save it, save_login() checks again.
    auto& svc = Passwords::PasswordManagerService::the();
    auto origin_url = login.origin_url;
    auto username = login.username;
    auto password = login.password;
    Passwords::cleanse_string(login.password);
    svc.classify_submitted_credential(
        origin_url,
        username,
        password,
        [this, tab_ptr = QPointer(&tab), login = PendingLogin { login.host, origin_url, username, password }, show_save_bar](Passwords::PasswordManagerService::SaveMatchInfo match_info) mutable {
            if (!tab_ptr || !is_enabled()) {
                Passwords::cleanse_string(login.password);
                return;
            }
            using Kind = Passwords::PasswordManagerService::SaveMatchInfo::Kind;
            if (match_info.kind == Kind::AlreadyIdentical) {
                Passwords::cleanse_string(login.password);
                return;
            }
            if (match_info.kind == Kind::UpdateExisting && match_info.existing.has_value()) {
                auto* bar = save_bar_for(*tab_ptr);
                if (!bar) {
                    Passwords::cleanse_string(login.password);
                    return;
                }
                auto existing = *match_info.existing;
                bar->show_update_prompt(
                    *tab_ptr,
                    login.host,
                    existing,
                    [this, tab_ptr, login, existing]() {
                        if (tab_ptr)
                            update_login(*tab_ptr, login, existing);
                    },
                    [this, tab_ptr, login, existing]() {
                        if (tab_ptr)
                            create_login(*tab_ptr, login, existing.provider);
                    },
                    [] {});
            } else {
                show_save_bar(*tab_ptr, login);
            }
            Passwords::cleanse_string(login.password);
        });
    Passwords::cleanse_string(password);
}

void PasswordsModule::save_login(Ladybird::Tab& tab, PendingLogin login, Passwords::ProviderKind kind)
{
    auto& svc = Passwords::PasswordManagerService::the();
    if (!svc.provider(kind))
        return;

    // The vault may have this username already (it may have been locked when the bar came up, or the match was in
    // another vault). The user asked to save, so bring that login up to date instead of adding a second one.
    auto save_into_unlocked = [this, kind](Ladybird::Tab& tab, PendingLogin login) {
        auto origin_url = login.origin_url;
        auto username = login.username;
        auto password = login.password;
        Passwords::PasswordManagerService::the().classify_submitted_credential(
            origin_url,
            username,
            password,
            [this, tab_ptr = QPointer(&tab), login, kind](Passwords::PasswordManagerService::SaveMatchInfo match_info) mutable {
                using Kind = Passwords::PasswordManagerService::SaveMatchInfo::Kind;
                if (!tab_ptr) {
                    Passwords::cleanse_string(login.password);
                    return;
                }
                if (match_info.existing.has_value()) {
                    if (match_info.kind == Kind::AlreadyIdentical) {
                        if (auto* bar = save_bar_for(*tab_ptr))
                            bar->show_saved_notice(*tab_ptr, QString("%1 already has this login.").arg(provider_display_name(kind)));
                    } else {
                        update_login(*tab_ptr, login, *match_info.existing);
                    }
                } else {
                    create_login(*tab_ptr, login, kind);
                }
                Passwords::cleanse_string(login.password);
            },
            kind);
        Passwords::cleanse_string(password);
        Passwords::cleanse_string(login.password);
    };

    if (svc.provider(kind)->status() == Passwords::ProviderState::Unlocked) {
        save_into_unlocked(tab, std::move(login));
        return;
    }

    wait_for_unlock(tab, kind, [tab_ptr = QPointer(&tab), login, save_into_unlocked](bool unlocked) mutable {
        if (!tab_ptr || !unlocked) {
            Passwords::cleanse_string(login.password);
            return;
        }
        save_into_unlocked(*tab_ptr, login);
        Passwords::cleanse_string(login.password);
    });
}

void PasswordsModule::create_login(Ladybird::Tab& tab, PendingLogin const& login, Passwords::ProviderKind kind)
{
    Passwords::NewLogin new_login;
    new_login.name = login.host;
    new_login.username = login.username;
    new_login.password = login.password;
    new_login.uris.push_back({ login.origin_url, Passwords::UriMatchType::BaseDomain });

    Passwords::PasswordManagerService::the().create_login(
        kind,
        new_login,
        [this, tab_ptr = QPointer(&tab), login = login, kind](std::optional<Passwords::CredentialSummary> saved, std::string const& error) mutable {
            if (tab_ptr) {
                if (auto* bar = save_bar_for(*tab_ptr)) {
                    if (saved.has_value()) {
                        bar->show_saved_notice(*tab_ptr, QString("Saved the login for %1 to %2.").arg(QString::fromStdString(login.host), provider_display_name(kind)));
                    } else {
                        bar->show_error(
                            *tab_ptr,
                            QString("Couldn't save the login to %1. %2").arg(provider_display_name(kind), QString::fromStdString(error)),
                            [this, tab_ptr, login, kind] {
                                if (tab_ptr)
                                    save_login(*tab_ptr, login, kind);
                            });
                    }
                }
            }
            Passwords::cleanse_string(login.password);
        });
    Passwords::cleanse_string(new_login.password);
}

void PasswordsModule::update_login(Ladybird::Tab& tab, PendingLogin const& login, Passwords::CredentialSummary const& existing)
{
    Passwords::UpdatedLogin update;
    update.password = login.password;
    // A login saved without a username (a password-only form) picks up the one the user just signed in with.
    if (existing.username.empty() && !login.username.empty())
        update.username = login.username;

    Passwords::PasswordManagerService::the().update_login(
        existing,
        update,
        [this, tab_ptr = QPointer(&tab), login = login, existing](std::optional<Passwords::CredentialSummary> saved, std::string const& error) mutable {
            if (tab_ptr) {
                if (auto* bar = save_bar_for(*tab_ptr)) {
                    if (saved.has_value()) {
                        bar->show_saved_notice(*tab_ptr, QString("Updated the password for %1 in %2.").arg(QString::fromStdString(login.host), provider_display_name(existing.provider)));
                    } else {
                        bar->show_error(
                            *tab_ptr,
                            QString("Couldn't update the password in %1. %2").arg(provider_display_name(existing.provider), QString::fromStdString(error)),
                            [this, tab_ptr, login, existing] {
                                if (tab_ptr)
                                    update_login(*tab_ptr, login, existing);
                            });
                    }
                }
            }
            Passwords::cleanse_string(login.password);
        });
    if (update.password)
        Passwords::cleanse_string(*update.password);
}

void PasswordsModule::wait_for_unlock(Ladybird::Tab& tab, Passwords::ProviderKind kind, std::function<void(bool)> on_done)
{
    auto* st = state_for(&tab);
    if (!st) {
        on_done(false);
        return;
    }

    // One wait per tab: a newer save replaces an older one that is still waiting.
    if (st->unlock_wait)
        st->unlock_wait->finish(false);

    auto wait = std::make_shared<UnlockWait>();
    wait->on_done = std::move(on_done);
    st->unlock_wait = wait;

    auto& svc = Passwords::PasswordManagerService::the();
    wait->connection = QObject::connect(&svc, &Passwords::PasswordManagerService::stateChanged, &tab, [this, wait, kind] {
        auto* provider = Passwords::PasswordManagerService::the().provider(kind);
        if (!provider || provider->status() != Passwords::ProviderState::Unlocked)
            return;
        if (m_popover)
            m_popover->hide();
        wait->finish(true);
    });
    QTimer::singleShot(UNLOCK_WAIT_MS, &tab, [wait] { wait->finish(false); });

    // A vault that's already unlocking or syncing needs nothing from the user.
    auto* provider = svc.provider(kind);
    if (!provider || (provider->status() != Passwords::ProviderState::Locked && provider->status() != Passwords::ProviderState::Error))
        return;

    // Try Touch ID first where this vault has it, then fall back to the popover, which lists the locked vaults with
    // their unlock fields.
    if (kind != Passwords::ProviderKind::OnePassword && provider->status() == Passwords::ProviderState::Locked
        && provider->capabilities().supports_biometric_unlock) {
        Passwords::UnlockRequest request;
        request.method = Passwords::UnlockMethod::Biometric;
        provider->unlock(request, [this, tab_ptr = QPointer(&tab), wait](bool ok, std::string) {
            if (!ok && !wait->done && tab_ptr)
                open_unlock_popover(*tab_ptr);
        });
        return;
    }
    open_unlock_popover(tab);
}

void PasswordsModule::open_unlock_popover(Ladybird::Tab& tab)
{
    open_popover(tab);
    // The unlock fields are on the Vault tab, whichever tab the popover was last left on.
    if (m_popover)
        m_popover->show_logins_tab();
}

void PasswordsModule::UnlockWait::finish(bool unlocked)
{
    if (done)
        return;
    done = true;
    QObject::disconnect(connection);
    if (auto callback = std::move(on_done))
        callback(unlocked);
}

void PasswordsModule::fill_credential(Ladybird::Tab& tab, Passwords::CredentialSummary const& summary)
{
    if (!tab.is_loaded() || !is_autofill_allowed())
        return;

    auto* st = state_for(&tab);
    Web::HTML::CrossProcessId frame_id {};
    Optional<URL::Origin> expected_origin;
    auto field_kind = Passwords::AutofillFieldKind::None;

    if (st && st->focused_frame_origin.has_value()) {
        frame_id = st->focused_frame_id;
        expected_origin = *st->focused_frame_origin;
        field_kind = st->focused_field_kind;
    } else {
        expected_origin = tab.url().origin();
    }

    if (!expected_origin.has_value())
        return;

    hide_inline_popover();

    Passwords::PasswordManagerService::the().reveal_secret(
        summary,
        [tab_ptr = QPointer(&tab), frame_id, expected_origin = *expected_origin, field_kind](std::optional<Passwords::CredentialSecret> secret, std::string const&) {
            if (!tab_ptr || !tab_ptr->is_loaded() || !secret)
                return;

            if (field_kind == Passwords::AutofillFieldKind::OneTimeCode) {
                std::string otp;
                if (secret->totp_uri) {
                    if (auto code = Passwords::Totp::generate_from_uri(*secret->totp_uri, now_epoch_seconds()))
                        otp = std::move(code->code);
                } else if (secret->precomputed_totp) {
                    otp = *secret->precomputed_totp;
                }
                if (!otp.empty())
                    tab_ptr->view().fill_focused_field(frame_id, expected_origin, to_utf16(otp));
                Passwords::cleanse_string(otp);
                return;
            }

            tab_ptr->view().fill_credentials(frame_id, expected_origin, to_utf16(secret->username), to_utf16(secret->password));
            if (secret->totp_uri) {
                if (auto code = Passwords::Totp::generate_from_uri(*secret->totp_uri, now_epoch_seconds()))
                    Passwords::PasswordManagerService::the().copy_secret_to_clipboard(code->code);
            }
        });
}

void PasswordsModule::fill_focused_value(Ladybird::Tab& tab, std::string const& value)
{
    if (!tab.is_loaded() || !is_autofill_allowed() || value.empty())
        return;
    auto* st = state_for(&tab);
    Web::HTML::CrossProcessId frame_id = st ? st->focused_frame_id : Web::HTML::CrossProcessId {};
    URL::Origin expected_origin = (st && st->focused_frame_origin.has_value()) ? *st->focused_frame_origin : tab.url().origin();
    tab.view().fill_focused_field(frame_id, expected_origin, to_utf16(value));
}

void PasswordsModule::open_popover(Ladybird::Tab& tab, bool focus_search, bool show_generator)
{
    if (!is_enabled() || !tab.is_loaded())
        return;
    hide_inline_popover();

    if (!m_popover) {
        m_popover = new Passwords::PasswordPopover(&m_window);
        m_popover->on_visibility_change = [this](bool visible) {
            if (m_toolbar_action)
                m_toolbar_action->setChecked(visible);
        };
        m_popover->on_fill_credential = [this](Passwords::CredentialSummary const& cred) {
            if (auto* current = m_window.current_tab())
                fill_credential(*current, cred);
        };
        m_popover->on_fill_generated_password = [this](std::string const& pw) {
            if (auto* current = m_window.current_tab())
                fill_focused_value(*current, pw);
        };
        m_popover->on_open_setup = [this](Passwords::ProviderKind kind) {
            open_setup_dialog(kind);
        };
    }

    auto* st = state_for(&tab);
    std::string target_url = (st && st->focused_frame_origin.has_value())
        ? origin_to_url_string(*st->focused_frame_origin)
        : url_to_std_string(tab.url());
    m_popover->set_page_url(std::move(target_url));
    m_popover->refresh();

    if (show_generator)
        m_popover->show_generator_tab();

    // The popover hangs from the key button, or from the address field while the button is out of sight.
    if (m_toolbar_button && m_toolbar_button->isVisible())
        m_window.toolbar().move_popover_to_button(*m_popover, *m_toolbar_button);
    else
        Ladybird::move_popover_below(*m_popover, tab.location_edit(), Ladybird::PopoverAlignment::Trailing);
    m_popover->show();
    if (focus_search)
        m_popover->focus_search();
}

bool PasswordsModule::unlock_with_biometrics(Function<void(bool ok)> on_done)
{
    auto& svc = Passwords::PasswordManagerService::the();
    for (auto* p : svc.enabled_providers()) {
        if (p->kind() == Passwords::ProviderKind::OnePassword || p->status() != Passwords::ProviderState::Locked)
            continue;
        if (!p->capabilities().supports_biometric_unlock)
            continue;
        Passwords::UnlockRequest req;
        req.method = Passwords::UnlockMethod::Biometric;
        auto shared_done = std::make_shared<Function<void(bool)>>(move(on_done));
        p->unlock(req, [shared_done](bool ok, std::string) {
            if (*shared_done)
                (*shared_done)(ok);
        });
        return true;
    }
    return false;
}

bool PasswordsModule::finish_duo_in(Ladybird::Tab& tab, URL::URL const& url)
{
    if (!Passwords::PasswordManagerService::the().offer_navigation(url_to_std_string(url)))
        return false;
    // The Duo window has done its job; close its tab before the page hands off to bitwarden://.
    QTimer::singleShot(0, &m_window, [this, tab_ptr = QPointer(&tab)] {
        if (!tab_ptr)
            return;
        if (auto index = m_window.tab_index(tab_ptr.data()); index >= 0)
            m_window.request_to_close_tab(index);
    });
    return true;
}

void PasswordsModule::open_setup_dialog(Passwords::ProviderKind initial_tab)
{
    Passwords::ProviderSetupDialog dialog(&m_window, initial_tab);
    // Block only this window, so Duo's sign-in window stays usable while the dialog waits.
    dialog.setWindowModality(Qt::WindowModal);
    dialog.on_open_url = [](QString const& url) {
        auto parsed = URL::Parser::basic_parse(ak_string_from_qstring(url));
        if (!parsed.has_value())
            return;
        Ladybird::Application::the().new_window({ parsed.release_value() }, {}, Ladybird::BrowserWindow::IsPopupWindow::Yes);
    };
    m_setup_dialog = &dialog;
    dialog.exec();
    m_setup_dialog = nullptr;
    update_all_actions();
}

void PasswordsModule::autofill_top_match_or_open(Ladybird::Tab& tab)
{
    if (!is_autofill_allowed() || !tab.is_loaded())
        return;

    auto& svc = Passwords::PasswordManagerService::the();
    if (!svc.any_provider_unlocked()) {
        // The autofill shortcut goes straight to Touch ID when a vault has it, then fills.
        bool started = unlock_with_biometrics([this, tab_ptr = QPointer(&tab)](bool ok) {
            if (!tab_ptr)
                return;
            if (ok && Passwords::PasswordManagerService::the().any_provider_unlocked())
                autofill_top_match_or_open(*tab_ptr);
            else
                open_popover(*tab_ptr);
        });
        if (!started)
            open_popover(tab);
        return;
    }

    auto* st = state_for(&tab);
    std::string target_url = (st && st->focused_frame_origin.has_value())
        ? origin_to_url_string(*st->focused_frame_origin)
        : url_to_std_string(tab.url());

    auto matches = svc.match_for_url(target_url);
    if (matches.size() == 1) {
        fill_credential(tab, matches[0]);
        return;
    }
    open_popover(tab);
}

void PasswordsModule::copy_top_totp(Ladybird::Tab& tab)
{
    if (!tab.is_loaded())
        return;
    auto& svc = Passwords::PasswordManagerService::the();
    auto matches = svc.match_for_url(url_to_std_string(tab.url()));
    for (auto const& m : matches) {
        if (!m.has_totp)
            continue;
        svc.reveal_secret(m, [](std::optional<Passwords::CredentialSecret> secret, std::string const&) {
            if (!secret)
                return;
            if (secret->totp_uri) {
                if (auto code = Passwords::Totp::generate_from_uri(*secret->totp_uri, now_epoch_seconds()))
                    Passwords::PasswordManagerService::the().copy_secret_to_clipboard(code->code);
            } else if (secret->precomputed_totp) {
                Passwords::PasswordManagerService::the().copy_secret_to_clipboard(*secret->precomputed_totp);
            }
        });
        return;
    }
}

void PasswordsModule::extend_editable_context_menu(Ladybird::Tab& tab, Ladybird::Menu& menu, URL::URL const& url)
{
    if (!is_autofill_allowed())
        return;

    auto url_str = url_to_std_string(url);
    auto& svc = Passwords::PasswordManagerService::the();
    auto matches = svc.match_for_url(url_str);

    if (!matches.empty()) {
        auto top = matches[0];
        auto label = MUST(String::formatted("Fill Login ({})", StringView { top.username.empty() ? top.name.data() : top.username.data(), top.username.empty() ? top.name.size() : top.username.size() }));
        menu.add_action(Ladybird::Action::create(label, Ladybird::ActionID::SuperbirdModuleAction, [this, tab_ptr = QPointer(&tab), top] {
            if (tab_ptr && is_enabled())
                fill_credential(*tab_ptr, top);
        }));
    } else {
        menu.add_action(Ladybird::Action::create("Fill Login…"sv, Ladybird::ActionID::SuperbirdModuleAction, [this, tab_ptr = QPointer(&tab)] {
            if (tab_ptr && is_enabled())
                open_popover(*tab_ptr);
        }));
    }

    bool has_totp = false;
    for (auto const& m : matches) {
        if (m.has_totp) {
            has_totp = true;
            break;
        }
    }
    if (has_totp) {
        menu.add_action(Ladybird::Action::create("Copy TOTP Code"sv, Ladybird::ActionID::SuperbirdModuleAction, [this, tab_ptr = QPointer(&tab)] {
            if (tab_ptr && is_enabled())
                copy_top_totp(*tab_ptr);
        }));
    }

    menu.add_action(Ladybird::Action::create("Generate Strong Password"sv, Ladybird::ActionID::SuperbirdModuleAction, [this, tab_ptr = QPointer(&tab)] {
        if (tab_ptr && is_enabled()) {
            auto pw = Passwords::PasswordGenerator::generate_password();
            fill_focused_value(*tab_ptr, pw);
            Passwords::PasswordManagerService::the().copy_secret_to_clipboard(pw);
            Passwords::cleanse_string(pw);
        }
    }));
}

bool PasswordsModule::can_run(PasswordsCommand command) const
{
    if (!is_enabled())
        return false;
    auto& svc = Passwords::PasswordManagerService::the();
    switch (command) {
    case PasswordsCommand::AutofillLogin:
    case PasswordsCommand::OpenPopover:
    case PasswordsCommand::SearchPasswords:
    case PasswordsCommand::GeneratePassword:
        return m_window.current_tab() && m_window.current_tab()->is_loaded();
    case PasswordsCommand::CopyTotp:
        return m_window.current_tab() && m_window.current_tab()->is_loaded() && svc.any_provider_unlocked();
    case PasswordsCommand::SyncVaults:
    case PasswordsCommand::LockAllVaults:
        return svc.any_provider_unlocked();
    }
    return false;
}

void PasswordsModule::run(PasswordsCommand command)
{
    if (!can_run(command))
        return;
    auto* tab = m_window.current_tab();
    switch (command) {
    case PasswordsCommand::AutofillLogin:
        if (tab)
            autofill_top_match_or_open(*tab);
        break;
    case PasswordsCommand::OpenPopover:
        if (tab)
            open_popover(*tab);
        break;
    case PasswordsCommand::SearchPasswords:
        if (tab)
            open_popover(*tab, /* focus_search */ true);
        break;
    case PasswordsCommand::CopyTotp:
        if (tab)
            copy_top_totp(*tab);
        break;
    case PasswordsCommand::GeneratePassword:
        if (tab)
            open_popover(*tab, /* focus_search */ false, /* show_generator */ true);
        break;
    case PasswordsCommand::SyncVaults:
        Passwords::PasswordManagerService::the().sync_all();
        break;
    case PasswordsCommand::LockAllVaults:
        Passwords::PasswordManagerService::the().lock_all();
        break;
    }
}

}
