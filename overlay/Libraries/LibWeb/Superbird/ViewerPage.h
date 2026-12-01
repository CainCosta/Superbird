/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Forward.h>
#include <AK/Utf16View.h>
#include <LibURL/Forward.h>
#include <LibWeb/Forward.h>

namespace Web::Superbird {

// The pages Superbird writes around a file it shows keep the response's policy container, so a strict style-src would
// drop their style sheet and with it the tabs. This lets the page's own style element (found by its id, which content
// in the page can't take) apply anyway. Call it before any content goes in.
void keep_viewer_style(DOM::Document&, Utf16View style_element_id);

// The name a viewer shows for a file: its file name, or for a URL with none (an API's root, say) its host, so a query or
// a token in it isn't shown, or else the fallback.
Utf16String viewer_file_name(URL::URL const&, StringView fallback);

// Fills in the bar at the top of a viewer: the file's name, and a download link for a file from the web. A local file
// is already on disk, so its download link is removed.
void fill_viewer_bar(DOM::Element& name, DOM::Element& download, URL::URL const&, Utf16String const& file_name);

// Checks the radio button with this id, which switches the page to its view.
void select_viewer_tab(DOM::Document&, Utf16View radio_button_id);

// Puts a paragraph of text, with this class, at the top of a view.
void add_viewer_note(DOM::Element& view, Utf16String const& text, Utf16String const& css_class);

}
