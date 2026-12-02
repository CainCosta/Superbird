/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/CommandActions.h>
#include <UI/Qt/Superbird/Modules/SplitView/SplitViewActions.h>

namespace Superbird {

void register_split_view_actions(ModuleRegistry& registry, SplitCommandHandler& handler)
{
    register_command_actions(registry, SPLIT_VIEW_MODULE_ID, SPLIT_VIEW_ACTION_CATEGORY, SPLIT_VIEW_ACTIONS, handler);
}

}
