/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Function.h>
#include <LibWebView/Forward.h>
#include <UI/Qt/WebUIPage.h>

namespace Superbird {

// One open about:newtab. The page asks for what it shows (search engines, frequently visited sites, recently closed
// tabs, workspaces) and sends back what the user did with it.
class NewTabPage final : public Ladybird::WebUIPage {
public:
    NewTabPage(u64 web_ui_id, WebView::IsPrivate);
    virtual ~NewTabPage() override;

    virtual void received_message(String const& name, JsonValue const& data) override;

    // Makes about:newtab a page of the module's. Done once, when the module is registered.
    static void register_page();

private:
    void send_state();
    void send_suggestions(JsonValue const&);
    void open_in_new_tab(JsonValue const&);
    void pin_site(JsonValue const&);
    void unpin_site(JsonValue const&);
    void move_pinned_site(JsonValue const&);
    void hide_site(JsonValue const&);
    void reopen_closed(JsonValue const&);
    void switch_workspace(JsonValue const&);
    void trigger_action(StringView action_id);

    WebView::IsPrivate m_is_private { WebView::IsPrivate::No };
    Function<void()> m_cancel_suggestions;
};

}
