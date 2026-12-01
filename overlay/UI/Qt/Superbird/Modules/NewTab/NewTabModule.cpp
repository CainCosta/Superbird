/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Array.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabModule.h>
#include <UI/Qt/Superbird/Modules/NewTab/NewTabPage.h>

namespace Superbird {

static constexpr Array<ModuleOption, 3> OPTIONS { {
    { .id = NewTabModule::FREQUENT_SITES_OPTION, .label = "Show frequently visited sites"sv, .description = "The sites you visit most, and the ones you pin. Hover a site to pin it or take it off."sv },
    { .id = NewTabModule::JUMP_TO_OPTION, .label = "Show Bookmarks, History, Downloads and Passwords buttons"sv },
    { .id = NewTabModule::PICK_UP_OPTION, .label = "Show recently closed tabs and other workspaces"sv },
} };

ModuleInfo NewTabModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "New Tab"sv,
        .description = "A start page for new tabs and windows: search any engine just once, your most visited sites, quick buttons to Bookmarks and History, and tabs to pick up again. Switched off, new tabs are blank."sv,
        .enabled_by_default = true,
        .options = OPTIONS.span(),
        .shortcuts = {},
    };
}

void NewTabModule::register_actions(ModuleRegistry&)
{
    // NB: The page is the browser's for the whole run. While the module is off, it tells the page to stay blank.
    NewTabPage::register_page();
}

NewTabModule::NewTabModule(Ladybird::BrowserWindow&)
{
}

NewTabModule::~NewTabModule() = default;

}
