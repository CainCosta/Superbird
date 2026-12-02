/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/String.h>
#include <AK/Types.h>

namespace Hub {

class View;

// What Superbird's AI tools ask of a view in the Hub: run JavaScript, list cookies and storage, take a picture of the
// whole document, keep a page's context menus closed for a moment, and watch the page's console and network. The
// request and its answer are JSON, so the UI and the Hub share one pair of messages for all of them. The answer goes
// back with view_superbird_devtools_reply; what a watched page does goes back with view_superbird_devtools_events.
void handle_superbird_devtools_request(View&, u64 view_id, u64 request_id, String const& request_json);

}
