/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <AK/HashMap.h>
#include <AK/Optional.h>
#include <AK/OwnPtr.h>
#include <AK/Utf16String.h>
#include <AK/Vector.h>
#include <AK/kmalloc.h>
#include <LibURL/Origin.h>
#include <LibWebCommon/HTML/CrossProcessId.h>
#include <LibWebCommon/PixelUnits.h>
#include <UI/Qt/Superbird/Core/Module.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordProvider.h>
#include <UI/Qt/Superbird/Modules/Passwords/Core/PasswordsActions.h>
#include <UI/Qt/Superbird/Modules/Passwords/UI/SaveCredentialBar.h>

#include <QMetaObject>
#include <QPointer>

#include <functional>
#include <memory>
#include <string>
#include <vector>

class QAction;
class QToolButton;

namespace Ladybird {
class BrowserWindow;
class Menu;
class Tab;
}

namespace Superbird {

namespace Passwords {
class InlineAutofillPopover;
class PasswordPopover;
class ProviderSetupDialog;
}

class PasswordsModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = PASSWORDS_MODULE_ID;

    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit PasswordsModule(Ladybird::BrowserWindow&);
    virtual ~PasswordsModule() override;

    virtual StringView id() const override { return MODULE_ID; }
    virtual void on_enabled_changed(bool enabled) override;
    virtual void on_settings_changed() override;
    virtual void on_chrome_style_changed() override;

    virtual void on_tab_added(Ladybird::Tab&) override;
    virtual void on_tab_removed(Ladybird::Tab&) override;
    virtual void on_tab_replaced(Ladybird::Tab const& old_tab, Ladybird::Tab& new_tab) override;
    virtual void on_active_tab_changed(Ladybird::Tab*) override;

    virtual void extend_editable_context_menu(Ladybird::Tab&, Ladybird::Menu&, URL::URL const&) override;

    bool can_run(PasswordsCommand) const;
    void run(PasswordsCommand);

private:
    // A login the page just signed in with, on its way to a password manager.
    struct PendingLogin {
        std::string host;
        std::string origin_url;
        std::string username;
        std::string password;
    };

    // A save waiting for the user to unlock the vault it goes to.
    struct UnlockWait {
        QMetaObject::Connection connection;
        std::function<void(bool unlocked)> on_done;
        bool done { false };
        void finish(bool unlocked);
    };

    struct TabState {
        AK_ALLOC_WITH_KMALLOC;

        QPointer<Ladybird::Tab> tab;
        bool view_is_attached { false };
        QMetaObject::Connection loaded_connection;
        Optional<u64> navigation_listener_id;

        Web::HTML::CrossProcessId focused_frame_id {};
        Optional<URL::Origin> focused_frame_origin;
        Passwords::AutofillFieldKind focused_field_kind { Passwords::AutofillFieldKind::None };
        Optional<Web::DevicePixelRect> focused_input_rect;
        bool focused_has_username { false };
        bool focused_has_password { false };

        // The old document stays active from the start of a top-level navigation until the new one commits, and a
        // field report from it in that window would anchor the dropdown with the old site's logins over the new page.
        // Until the load finishes, reports from the outgoing page's origins are dropped. Only those origins, so the
        // new page's own cross-origin frames, such as an embedded sign-in, still get their dropdown while it loads.
        Optional<URL::Origin> committed_origin;
        Optional<URL::Origin> last_field_origin;
        Vector<URL::Origin> outgoing_origins;

        // The field whose inline dropdown was dismissed with Escape, or used to fill it. The page reports the focused
        // field again after every key and change of value, and the dropdown stays away for that field until focus
        // moves to another one. The page reports no identity for the input, so it is told apart by its frame, kind
        // and place: stacked fields such as a new password and its confirmation differ in their vertical position.
        struct DismissedField {
            Web::HTML::CrossProcessId frame_id {};
            Passwords::AutofillFieldKind kind { Passwords::AutofillFieldKind::None };
            int x { 0 };
            int y { 0 };
            int width { 0 };
            bool operator==(DismissedField const&) const = default;
        };
        Optional<DismissedField> dismissed_field;

        OwnPtr<Passwords::SaveCredentialBar> save_bar;
        Passwords::SignInMemory sign_in_memory;
        std::shared_ptr<UnlockWait> unlock_wait;
    };

    bool is_enabled() const;
    bool is_autofill_allowed() const;
    void install();
    void uninstall();
    void attach(Ladybird::Tab&);
    void attach_view(TabState&);
    void detach(Ladybird::Tab&);
    TabState* state_for(Ladybird::Tab*);
    TabState const* state_for(Ladybird::Tab*) const;

    void update_action(TabState&);
    void update_all_actions();
    void update_toolbar_action();
    void remove_toolbar_button();
    void open_popover(Ladybird::Tab&, bool focus_search = false, bool show_generator = false);
    void open_setup_dialog(Passwords::ProviderKind initial_tab);
    void open_unlock_popover(Ladybird::Tab&);
    bool finish_duo_in(Ladybird::Tab&, URL::URL const&);
    // Starts a Touch ID / keyring unlock of the first locked vault that has one; false if none does.
    bool unlock_with_biometrics(Function<void(bool ok)> on_done);
    void hide_inline_popover();

    void handle_focused_field_changed(
        Ladybird::Tab&,
        Web::HTML::CrossProcessId frame_id,
        Optional<URL::Origin> const& frame_origin,
        u8 field_kind,
        Optional<Web::DevicePixelRect> const& input_rect,
        bool has_username,
        bool has_password);

    void handle_submitted_credentials(
        Ladybird::Tab&,
        URL::Origin const& origin,
        Utf16String const& username,
        Utf16String const& password);

    std::vector<Passwords::SaveTarget> save_targets_for(std::string const& origin_url) const;
    Passwords::SaveCredentialBar* save_bar_for(Ladybird::Tab&);
    void offer_to_save(Ladybird::Tab&, PendingLogin);
    void save_login(Ladybird::Tab&, PendingLogin, Passwords::ProviderKind);
    void create_login(Ladybird::Tab&, PendingLogin const&, Passwords::ProviderKind);
    void update_login(Ladybird::Tab&, PendingLogin const&, Passwords::CredentialSummary const&);
    void wait_for_unlock(Ladybird::Tab&, Passwords::ProviderKind, std::function<void(bool unlocked)>);

    void fill_credential(Ladybird::Tab&, Passwords::CredentialSummary const&);
    void fill_focused_value(Ladybird::Tab&, std::string const& value);
    void autofill_top_match_or_open(Ladybird::Tab&);
    void copy_top_totp(Ladybird::Tab&);

    Ladybird::BrowserWindow& m_window;
    HashMap<Ladybird::Tab*, NonnullOwnPtr<TabState>> m_tabs;
    QPointer<Passwords::PasswordPopover> m_popover;
    QPointer<QAction> m_toolbar_action;
    QPointer<QToolButton> m_toolbar_button;
    QPointer<Passwords::InlineAutofillPopover> m_inline_popover;
    QPointer<Passwords::ProviderSetupDialog> m_setup_dialog;
    QMetaObject::Connection m_service_connection;
};

}
