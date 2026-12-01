/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

namespace Ladybird {
class BrowserWindow;
}

namespace Superbird {

class ModuleRegistry;

inline constexpr StringView INLINE_AUTOCOMPLETE_MODULE_ID = "inline_autocomplete"sv;

// Inline Autocomplete: as you type in the address bar, the rest of an address you've been to is filled in after the
// caret, selected, and Return goes there. This is the browser's usual behavior, so the module is on by default; turning
// it off leaves the text as typed. The pages are still suggested in the list below the address bar, and Return goes to
// the text as typed unless one is picked (see WebView::Omnibox::set_inline_completion_enabled()).
class InlineAutocompleteModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = INLINE_AUTOCOMPLETE_MODULE_ID;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&) { }

    explicit InlineAutocompleteModule(Ladybird::BrowserWindow&);

    virtual StringView id() const override { return MODULE_ID; }

    virtual void on_enabled_changed(bool enabled) override;
};

}
