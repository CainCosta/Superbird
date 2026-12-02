/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibWebView/Forward.h>
#include <UI/Qt/WebUIPage.h>

#include <QPointer>

#include <memory>

namespace Ladybird {
class Tab;
}

namespace Superbird {

// One open about:customizations: the list of themes and scripts, the editor, and the review of a file being installed.
class SiteCustomizationsPage final : public Ladybird::WebUIPage {
public:
    SiteCustomizationsPage(u64 web_ui_id, WebView::IsPrivate);
    virtual ~SiteCustomizationsPage() override;

    virtual void received_message(String const& name, JsonValue const& data) override;

    // Makes about:customizations a page of the module's. Done once, when the module is registered.
    static void register_page();
    // Tells every open page what changed outside it: a file to review or a new file to start.
    static void refresh_open_pages();

private:
    // A page takes the draft waiting for it only on its first load, so a page already open never takes the one meant
    // for the new page.
    void send_state(Optional<String> note = {}, bool is_first_load = false);
    void send_item(JsonValue const&);
    void save(JsonValue const&);
    void install_pending(JsonValue const&);
    void restore(JsonValue const&);
    void export_item(JsonValue const&);
    void try_on_tab(JsonValue const&);
    // Ends the try in progress: any one when the person presses Stop trying, otherwise only this page's own.
    void stop_trial(bool by_person);
    void say(String message, bool is_error);

    size_t m_observer_id { 0 };
    bool m_is_private { false };
    // Libraries are read in the background, and the page may be closed before they arrive.
    std::shared_ptr<bool> m_alive { std::make_shared<bool>(true) };
    // Each kind of action that reads libraries counts its starts, and Cancel and Stop trying count too, so a late answer
    // to one that was replaced or called off is dropped. NB: Apart, so trying a file does not drop a save in progress.
    u64 m_save_generation { 0 };
    u64 m_install_generation { 0 };
    u64 m_try_generation { 0 };
    u64 m_restore_generation { 0 };
};

}
