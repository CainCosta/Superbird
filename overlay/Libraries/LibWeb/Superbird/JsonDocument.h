/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <LibGC/Ptr.h>
#include <LibWeb/Forward.h>
#include <LibWeb/WebIDL/ExceptionOr.h>
#include <LibWebCommon/MimeSniff/MimeType.h>

namespace Web::Superbird {

// Whether a JSON response opens in the JSON viewer rather than as plain text. Only a tab's own page does: JSON in a
// frame stays plain text, since pages that load JSON into frames read it back as text.
bool shows_json_viewer(HTML::NavigationParams const&);

// Loads a JSON response as a page with a collapsible tree, an indented view and the raw text, plus a download link
// for web files. Invalid JSON opens on the raw text. The page runs no scripts.
WebIDL::ExceptionOr<GC::Ref<DOM::Document>> load_json_document(HTML::NavigationParams const&, MimeSniff::MimeType const&);

}
