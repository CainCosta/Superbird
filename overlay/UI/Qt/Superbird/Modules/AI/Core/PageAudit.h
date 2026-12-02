/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/PageSnapshot.h>

#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

struct AuditFinding {
    // "missing-alt", "unnamed-button", "unnamed-link", "unlabeled-field", "heading-jump", "small-target".
    std::string rule;
    std::string ref;
    std::string detail;
};

// What a quick look at the page's accessibility tree finds: images with no text alternative, buttons and links with no
// name, fields with no label, headings that skip a level, and targets smaller than 24 by 24 CSS pixels (WCAG 2.2,
// 2.5.8). A start, not a full audit.
std::vector<AuditFinding> accessibility_audit(PageTree const&);
std::string format_audit(std::vector<AuditFinding> const&);

// The shape of an address's path, for grouping a site's pages: segments that are numbers, hashes, dates or long slugs
// become :param, so /products/123/reviews and /products/456/reviews share /products/:param/reviews.
std::string url_path_shape(std::string_view url);
// The selectors of a style sheet's rules, each once, in order, at most `limit`: those inside @media, @supports,
// @layer, @container and @-moz-document blocks too, and none of @font-face, @keyframes and the like.
std::vector<std::string> css_rule_selectors(std::string_view css, size_t limit = 50);

// The host of an http(s) address, lowercased, without a port; empty for anything else.
std::string url_host(std::string_view url);

}
