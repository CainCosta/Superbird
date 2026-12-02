/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <string_view>

namespace Superbird::Ai {

// An agent's answer is Markdown. The pane shows it rendered, in Qt's rich text, which knows only a little HTML and CSS.

// Colors the HTML carries itself, as Qt's rich text takes them (#rrggbb).
struct ChatMarkdownColors {
    // Behind code blocks.
    std::string code_background;
    // Table borders.
    std::string rule;
};

// Text that is still arriving, made to read as it will once it is whole: an emphasis, code span or link still open at
// the end is closed, a marker with nothing after it yet is left out, and a last line that would show its markers as
// text until it ends (the start of a fence, a rule, a table row, a table with only its header) waits for the rest.
std::string settle_streaming(std::string_view markdown);

// The answer as HTML for the pane. Raw HTML in it shows as text, images as links to them, and task boxes as ☐ and ☑.
// `streaming` settles text still arriving first.
std::string chat_markdown_html(std::string_view markdown, bool streaming, ChatMarkdownColors const&);

}
