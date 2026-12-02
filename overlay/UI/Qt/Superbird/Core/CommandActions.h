/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <UI/Qt/Superbird/Core/ModuleRegistry.h>

namespace Superbird {

// Registers one action per definition ({ command, id, title }), each asking the handler whether its command can run
// and running it through the handler.
template<typename Definitions, typename Handler>
void register_command_actions(ModuleRegistry& registry, StringView module_id, StringView category, Definitions const& definitions, Handler& handler)
{
    for (auto const& definition : definitions) {
        auto command = definition.command;
        registry.register_action(ActionDescriptor {
            .id = definition.id,
            .module_id = module_id,
            .title = definition.title,
            .category = category,
            .is_available = [&handler, command] { return handler.can_run(command); },
            .trigger = [&handler, command] { handler.run(command); },
        });
    }
}

}
