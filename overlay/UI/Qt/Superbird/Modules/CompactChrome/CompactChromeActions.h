/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>

namespace Superbird {

class ModuleRegistry;

inline constexpr StringView COMPACT_CHROME_MODULE_ID = "compact_chrome"sv;
inline constexpr StringView COMPACT_CHROME_ACTION_CATEGORY = "Compact Chrome"sv;
inline constexpr StringView COMPACT_CHROME_TOGGLE_ACTION_ID = "compact_chrome.toggle"sv;
inline constexpr StringView COMPACT_CHROME_TOGGLE_ACTION_TITLE = "Compact Chrome: Toggle Toolbar"sv;

// Runs the Compact Chrome command for the active window. Kept free of Qt so the registration is unit-testable.
class CompactChromeCommandHandler {
public:
    virtual ~CompactChromeCommandHandler() = default;
    virtual bool can_toggle() const = 0;
    virtual void toggle() = 0;
};

void register_compact_chrome_actions(ModuleRegistry&, CompactChromeCommandHandler&);

}
