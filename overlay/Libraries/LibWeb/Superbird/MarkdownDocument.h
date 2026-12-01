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

// Whether a response of this type is shown as rendered Markdown.
bool is_markdown_mime_type(MimeSniff::MimeType const&);

// Text types that upstream would download, which Superbird shows as plain text like other browsers: any text/*
// type it doesn't render some other way, and the application/* types that source code and config files get.
bool is_extra_plain_text_mime_type(MimeSniff::MimeType const&);

// Loads a Markdown response as a page that shows it rendered, with a switch to the source and a download link.
// Raw HTML in the Markdown goes through an allowlist, and the page runs no scripts.
WebIDL::ExceptionOr<GC::Ref<DOM::Document>> load_markdown_document(HTML::NavigationParams const&, MimeSniff::MimeType const&);

}
