/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/DOM/Document.h>
#include <LibWeb/HTML/HTMLStyleElement.h>
#include <LibWeb/Superbird/ViewerPage.h>

namespace Web::Superbird {

void keep_viewer_style(DOM::Document& document, Utf16View style_element_id)
{
    auto element = document.get_element_by_id(style_element_id);
    if (!element)
        return;
    if (auto* style = as_if<HTML::HTMLStyleElement>(*element))
        style->exempt_from_content_security_policy_for_superbird_viewer();
}

}
