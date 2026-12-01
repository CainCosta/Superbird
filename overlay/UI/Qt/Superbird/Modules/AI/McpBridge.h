/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

namespace Superbird::Ai {

// The program apps start to use the browser's tools: it speaks the Model Context Protocol on its standard input and
// output, and passes tool calls to the running browser on its private socket. It lists the tools whether or not the
// browser is running, and says so plainly when a call finds AI off or the browser closed. It never starts the browser.
int run_mcp_bridge();

}
