/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/StringView.h>
#include <UI/Qt/Application.h>
#include <UI/Qt/BrowserWindow.h>
#include <UI/Qt/Superbird/Core/WindowHost.h>

namespace Superbird {

// The module with this id in the active browser window, or null when no window is active.
// Lets a module's command handler route the action bus to whichever window has focus.
template<typename ModuleType>
ModuleType* active_window_module(StringView id)
{
    auto* window = Ladybird::Application::the().active_window_if_any();
    if (!window)
        return nullptr;
    return static_cast<ModuleType*>(window->superbird().module(id));
}

}
