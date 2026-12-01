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

// AI: lets apps such as Claude Desktop read the tabs of normal windows and click, type and open tabs in them through
// one Model Context Protocol connection. It is off until the person turns it on, and each app asks first.
class AiModule final : public SuperbirdModule {
public:
    AK_ALLOC_WITH_KMALLOC;

    static constexpr StringView MODULE_ID = "ai"sv;
    static ModuleInfo module_info();
    static void register_actions(ModuleRegistry&);

    explicit AiModule(Ladybird::BrowserWindow&);
    virtual ~AiModule() override;

    virtual StringView id() const override { return MODULE_ID; }
    virtual void on_enabled_changed(bool) override;
    virtual Optional<u32> tab_marker_rgb(Ladybird::Tab&) const override;

    Ladybird::BrowserWindow& window() { return m_window; }
    // Shows which apps may use the tabs, takes an approval back, and tells how to connect an app.
    void show_connections();

private:
    Ladybird::BrowserWindow& m_window;
};

}
