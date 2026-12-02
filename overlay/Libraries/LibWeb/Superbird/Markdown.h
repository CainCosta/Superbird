/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <string_view>

// NB: The unit test builds this file on its own, without LibWeb's generated export header.
#if __has_include(<LibWeb/Export.h>)
#    include <LibWeb/Export.h>
#else
#    define WEB_API
#endif

namespace Superbird::Markdown {

struct Options {
    // Raw HTML in the source is passed through as is. Without it, tags show as text.
    bool raw_html { true };
    // Images are images. Without them, an image shows as a link to it, named by its alt text.
    bool images { true };
    // A YAML block at the very top is set apart, as GitHub shows it.
    bool front_matter { true };
};

// Converts Markdown (CommonMark with the common GitHub extensions: tables, task lists, strikethrough and bare URL
// links) to HTML. With raw HTML on (the default), the caller must sanitize the result before it goes into a document.
// Headings get GitHub-style ids, so links to #some-heading work.
WEB_API std::string to_html(std::string_view markdown, Options const& options = {});

}
