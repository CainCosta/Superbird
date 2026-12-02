/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Core/CommandActions.h>
#include <UI/Qt/Superbird/Modules/Glance/GlanceActions.h>

namespace Superbird {

void register_glance_actions(ModuleRegistry& registry, GlanceCommandHandler& handler)
{
    register_command_actions(registry, GLANCE_MODULE_ID, GLANCE_ACTION_CATEGORY, GLANCE_ACTIONS, handler);
}

}
