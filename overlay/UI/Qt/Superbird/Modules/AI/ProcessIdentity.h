/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>

#include <optional>
#include <string>
#include <vector>

namespace Superbird::Ai {

// The processes that started whatever is on the other end of a connected local socket, nearest first: the one that
// connected must be superbird-mcp, this same program, so the list begins with the process that started it. Read from
// the operating system, which the program on the other end cannot change. Nothing when the other end is not this
// program or cannot be told.
std::optional<std::vector<LaunchingProcess>> launching_processes(int connected_socket);

}
