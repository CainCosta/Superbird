/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/CommandActions.h>
#include <UI/Qt/Superbird/Modules/TreeTabs/TreeTabsActions.h>

namespace Superbird {

void register_tree_tabs_actions(ModuleRegistry& registry, TreeTabsCommandHandler& handler)
{
    register_command_actions(registry, TREE_TABS_MODULE_ID, TREE_TABS_ACTION_CATEGORY, TREE_TABS_ACTIONS, handler);
}

}
