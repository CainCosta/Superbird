/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <vector>

namespace Superbird::Ai {

// The executables of the processes that started whatever is on the other end of a connected local socket, nearest first:
// the one that connected is superbird-mcp itself, so the list begins with the process that started it. Read from the
// operating system, which the program on the other end cannot change. Empty when it cannot be told.
std::vector<std::string> launching_executables(int connected_socket);

}
