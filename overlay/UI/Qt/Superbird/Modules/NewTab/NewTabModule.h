/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/kmalloc.h>
#include <UI/Qt/Superbird/Core/Module.h>

namespace Ladybird {

class BrowserWindow;

}

namespace Superbird {

class ModuleRegistry;

// New Tab: about:newtab becomes a start page with a search field that can search any engine just once, the sites
// visited most, buttons to Bookmarks, History, Downloads and Passwords, and recently closed tabs and other workspaces.
// Switched off, the page is blank, as in Ladybird.
class NewTabModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = "new_tab"sv;
    static constexpr StringView FREQUENT_SITES_OPTION = "frequent_sites"sv;
    static constexpr StringView JUMP_TO_OPTION = "jump_to"sv;
    static constexpr StringView PICK_UP_OPTION = "pick_up"sv;

    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit NewTabModule(Ladybird::BrowserWindow&);
    virtual ~NewTabModule() override;

    virtual StringView id() const override { return MODULE_ID; }
};

}
