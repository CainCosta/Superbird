/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <string_view>

namespace Superbird::Markdown {

// Converts Markdown (CommonMark with the common GitHub extensions: tables, task lists, strikethrough and bare URL
// links) to HTML. Raw HTML in the source is passed through as is, so the caller must sanitize the result before it
// goes into a document. Headings get GitHub-style ids, so links to #some-heading work.
std::string to_html(std::string_view markdown);

}
