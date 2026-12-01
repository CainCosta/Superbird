/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Utf16View.h>
#include <LibWeb/Forward.h>

namespace Web::Superbird {

// The pages Superbird writes around a file it shows keep the response's policy container, so a strict style-src would
// drop their style sheet and with it the tabs. This lets the page's own style element (found by its id, which content
// in the page can't take) apply anyway. Call it before any content goes in.
void keep_viewer_style(DOM::Document&, Utf16View style_element_id);

}
