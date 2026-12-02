/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace Superbird::Reader {
struct Node;
}

namespace Superbird::Ai {

// What an AI learns about a page to write a theme or script against, read from the page's HTML as the browser
// serialized it. Nothing here runs in the page, and no field's value is ever shown: a password field is named as one
// and nothing more.
class PageInspector {
public:
    explicit PageInspector(std::string_view html);
    ~PageInspector();

    struct Answer {
        std::string text;
        // Why there is no answer, in words for the AI. Empty when there is one.
        std::string error;
    };

    // The elements from the first one the selector matches (the body when it is empty), `depth` levels deep, with tags,
    // ids, classes, a few attributes and a short run of text.
    Answer outline(std::string_view selector, int depth) const;

    // The style declared for the first element the selector matches: the rules of the page's own style elements that
    // match it and its style attribute, in the order they appear, limited to the comma separated properties when given.
    // This is what the page writes, not the final values: style sheets in other files, the browser's defaults and
    // inheritance are not in it, and nor are rules that need a state such as :hover.
    // `extra_sheets` are style sheets the browser adds to the page (the person's themes), each with the name to show for
    // it; their rules are listed after the page's own.
    Answer declared_style(std::string_view selector, std::string_view properties, std::vector<std::pair<std::string, std::string>> const& extra_sheets = {}) const;

    // The HTML of the first element the selector matches (the whole document when it is empty), cut to `limit` bytes.
    // What fields hold is left out: the value of an input, the text of a textarea, and the content of a password field,
    // as is the code of inline scripts, which can hold a page's tokens.
    Answer html(std::string_view selector, size_t limit) const;

    // What tells one layout of a site from another: the classes of html and body, the ids and roles of the main
    // landmarks (header, nav, main, aside, footer and their roles), and the data- attributes on html and body.
    std::string layout_fingerprint() const;

    // How many elements the selector matches, or the words for why it cannot be used.
    Answer count(std::string_view selector) const;

private:
    std::unique_ptr<Reader::Node> m_document;
};

}
