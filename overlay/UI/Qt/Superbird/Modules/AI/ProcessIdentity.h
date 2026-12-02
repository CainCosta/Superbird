/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace Superbird::Ai {

// The processes that started whatever is on the other end of a connected local socket, nearest first: the one that
// connected must be superbird-mcp, this same program, so the list begins with the process that started it. Read from
// the operating system, which the program on the other end cannot change. Nothing when the other end is not this
// program or cannot be told.
std::optional<std::vector<LaunchingProcess>> launching_processes(int connected_socket);

// The process group of whatever is on the other end of a connected local socket, then the ids of the processes that
// started it, nearest first. The AI pane runs each agent in its own process group, so this tells which of its agents
// the other end belongs to. Empty when the other end cannot be told.
std::vector<int64_t> peer_lineage(int connected_socket);

}
