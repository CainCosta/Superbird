/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWebView/Omnibox.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Modules/InlineAutocomplete/InlineAutocompleteModule.h>

namespace Superbird {

ModuleInfo InlineAutocompleteModule::module_info()
{
    return {
        .id = MODULE_ID,
        .name = "Inline Autocomplete"sv,
        .description = "Fill in the rest of an address in the address bar as you type, from the sites you've been to. Turned off, the address bar keeps just what you type, and the sites still show in the list below it."sv,
        .enabled_by_default = true,
    };
}

// NB: The setting is one for the whole app, so every window's module sets it, to the same value.
InlineAutocompleteModule::InlineAutocompleteModule(Ladybird::BrowserWindow&)
{
    WebView::Omnibox::set_inline_completion_enabled(ModuleRegistry::the().is_enabled(MODULE_ID));
}

void InlineAutocompleteModule::on_enabled_changed(bool enabled)
{
    WebView::Omnibox::set_inline_completion_enabled(enabled);
}

}
