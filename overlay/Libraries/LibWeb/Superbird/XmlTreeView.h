/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <AK/Forward.h>
#include <LibURL/Forward.h>
#include <LibWeb/Forward.h>

namespace Web::Superbird {

// Whether an XML document loading into this navigation may be shown as a tree: only in a tab's own page, and only for
// generic XML types (an SVG image or an XHTML page renders as itself).
bool may_show_xml_tree(HTML::NavigationParams const&, StringView mime_essence);

// Once an XML document has parsed without errors, swaps its content for a page that shows its tree, unless its root
// element is HTML, SVG or MathML, which the browser renders. The page keeps the source text in a Raw tab.
void show_xml_tree_if_unstyled(DOM::Document&, String const& source, URL::URL const&);

}
