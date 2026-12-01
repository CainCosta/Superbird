/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Utf16String.h>
#include <LibURL/URL.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/ElementFactory.h>
#include <LibWeb/HTML/HTMLStyleElement.h>
#include <LibWeb/Namespace.h>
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

Utf16String viewer_file_name(URL::URL const& url, StringView fallback)
{
    auto file_name = url.basename();
    if (file_name.is_empty())
        file_name = url.serialized_host();
    if (file_name.is_empty())
        file_name = fallback;
    return Utf16String::from_utf8_with_replacement_character(file_name);
}

void fill_viewer_bar(DOM::Element& name, DOM::Element& download, URL::URL const& url, Utf16String const& file_name)
{
    MUST(name.set_text_content(file_name));
    if (url.scheme() == "file"sv) {
        download.remove();
        return;
    }
    download.set_attribute_value("href"_utf16_fly_string, Utf16String::from_utf8(url.serialize()));
    download.set_attribute_value("download"_utf16_fly_string, file_name);
}

void select_viewer_tab(DOM::Document& document, Utf16View radio_button_id)
{
    if (auto radio_button = document.get_element_by_id(radio_button_id))
        radio_button->set_attribute_value("checked"_utf16_fly_string, Utf16String {});
}

void add_viewer_note(DOM::Element& view, Utf16String const& text, Utf16String const& css_class)
{
    auto note = MUST(DOM::create_element(view.document(), "p"_utf16_fly_string, Namespace::HTML));
    note->set_attribute_value("class"_utf16_fly_string, css_class);
    MUST(note->set_text_content(text));
    view.insert_before(note, view.first_child());
}

}
