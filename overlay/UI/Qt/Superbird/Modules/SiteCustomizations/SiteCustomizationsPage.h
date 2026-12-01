/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWebView/Forward.h>
#include <UI/Qt/WebUIPage.h>

#include <memory>

namespace Superbird {

// One open about:customizations: the list of themes and scripts, the editor, and the review of a file being installed.
class SiteCustomizationsPage final : public Ladybird::WebUIPage {
public:
    SiteCustomizationsPage(u64 web_ui_id, WebView::IsPrivate);
    virtual ~SiteCustomizationsPage() override;

    virtual void received_message(String const& name, JsonValue const& data) override;

    // Makes about:customizations a page of the module's. Done once, when the module is registered.
    static void register_page();

private:
    void send_state(Optional<String> note = {});
    void send_item(JsonValue const&);
    void save(JsonValue const&);
    void install_pending();
    void export_item(JsonValue const&);
    void try_on_tab(JsonValue const&);
    void stop_trial();
    void say(String message, bool is_error);

    size_t m_observer_id { 0 };
    // Libraries are read in the background, and the page may be closed before they arrive.
    std::shared_ptr<bool> m_alive { std::make_shared<bool>(true) };
    // Incremented by every message that starts reading libraries, so a late answer to an earlier one is dropped.
    u64 m_generation { 0 };
};

}
