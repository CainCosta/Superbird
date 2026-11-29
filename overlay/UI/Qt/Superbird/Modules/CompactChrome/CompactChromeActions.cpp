/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/ModuleRegistry.h>
#include <UI/Qt/Superbird/Modules/CompactChrome/CompactChromeActions.h>

namespace Superbird {

void register_compact_chrome_actions(ModuleRegistry& registry, CompactChromeCommandHandler& handler)
{
    registry.register_action(ActionDescriptor {
        .id = COMPACT_CHROME_TOGGLE_ACTION_ID,
        .module_id = COMPACT_CHROME_MODULE_ID,
        .title = COMPACT_CHROME_TOGGLE_ACTION_TITLE,
        .category = COMPACT_CHROME_ACTION_CATEGORY,
        .is_available = [&handler] { return handler.can_toggle(); },
        .trigger = [&handler] { handler.toggle(); },
    });
}

}
