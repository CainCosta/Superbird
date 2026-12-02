/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/PageAudit.h>

#include <algorithm>

namespace Superbird::Ai {

static constexpr int MINIMUM_TARGET_SIZE = 24;
static constexpr size_t MAX_FINDINGS_PER_RULE = 25;

static bool is_blank(std::string_view text)
{
    return std::all_of(text.begin(), text.end(), [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; });
}

std::vector<AuditFinding> accessibility_audit(PageTree const& page)
{
    std::vector<AuditFinding> findings;
    std::vector<size_t> per_rule(6, 0);
    auto add = [&](size_t rule_index, std::string rule, PageNode const& node, std::string detail) {
        if (per_rule[rule_index]++ >= MAX_FINDINGS_PER_RULE)
            return;
        findings.push_back({ std::move(rule), PageTree::ref_for(node.id), std::move(detail) });
    };
    int last_heading = 0;
    for (auto const& node : page.nodes()) {
        // NB: An element with no size is not shown, so nothing is missed by a person looking at it.
        bool shown = node.width > 0 && node.height > 0;
        if (node.role == "image" || node.role == "img") {
            if (shown && is_blank(node.name))
                add(0, "missing-alt", node, "An image with no text alternative (alt).");
        } else if (node.role == "button") {
            if (shown && is_blank(node.name))
                add(1, "unnamed-button", node, "A button with no name: no text, aria-label or title.");
        } else if (node.role == "link") {
            if (shown && is_blank(node.name))
                add(2, "unnamed-link", node, "A link with no name" + (node.url.empty() ? std::string(".") : " (to " + node.url + ")."));
        } else if (node.role == "textbox" || node.role == "searchbox" || node.role == "combobox" || node.role == "checkbox"
            || node.role == "radio" || node.role == "slider" || node.role == "spinbutton" || node.role == "switch" || node.role == "listbox") {
            if (shown && is_blank(node.name))
                add(3, "unlabeled-field", node, "A " + node.role + " with no label.");
        }
        if (node.role == "heading" && node.heading_level > 0) {
            if (last_heading > 0 && node.heading_level > last_heading + 1)
                add(4, "heading-jump", node, "Heading level " + std::to_string(node.heading_level) + " follows level " + std::to_string(last_heading) + ", skipping a level.");
            last_heading = node.heading_level;
        }
        if (shown && (node.role == "button" || node.role == "link" || node.role == "checkbox" || node.role == "radio")
            && (node.width < MINIMUM_TARGET_SIZE || node.height < MINIMUM_TARGET_SIZE))
            add(5, "small-target", node, "A " + node.role + " of " + std::to_string(node.width) + "×" + std::to_string(node.height) + " CSS pixels, under 24×24.");
    }
    return findings;
}

std::string format_audit(std::vector<AuditFinding> const& findings)
{
    if (findings.empty())
        return "No problems found by the quick checks (alt text, button, link and field names, heading order, target size). This is not a full audit.";
    std::string text;
    for (auto const& finding : findings)
        text += finding.rule + " " + finding.ref + ": " + finding.detail + "\n";
    text += "Quick checks only (at most 25 of each kind); use read_page for the elements by ref.";
    return text;
}

static bool is_param_segment(std::string_view segment)
{
    if (segment.empty())
        return false;
    size_t digits = 0, hex = 0, dashes = 0;
    for (char c : segment) {
        if (c >= '0' && c <= '9')
            ++digits;
        if ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))
            ++hex;
        if (c == '-' || c == '_')
            ++dashes;
    }
    // A number, a hash or uuid, a date, or a slug of several words ("how-to-bake-bread").
    if (digits == segment.size())
        return true;
    if (hex == segment.size() && segment.size() >= 8)
        return true;
    if (segment.size() >= 32 && hex + dashes == segment.size())
        return true;
    if (digits > 0 && digits * 2 >= segment.size())
        return true;
    return dashes >= 3 || (dashes >= 2 && segment.size() > 20);
}

static std::string trimmed(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\n' || text.front() == '\t' || text.front() == '\r'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\n' || text.back() == '\t' || text.back() == '\r'))
        text.remove_suffix(1);
    return std::string(text);
}

static void collect_selectors(std::string_view css, std::vector<std::string>& out, size_t limit, int nesting)
{
    size_t at = 0;
    while (at < css.size() && out.size() < limit && nesting < 8) {
        auto open = css.find('{', at);
        if (open == std::string_view::npos)
            return;
        // The block's end, counting nested braces; strings are rare enough in selectors and bodies to read past.
        size_t depth = 1, close = open + 1;
        for (; close < css.size() && depth > 0; ++close) {
            if (css[close] == '{')
                ++depth;
            else if (css[close] == '}')
                --depth;
        }
        auto prelude = trimmed(css.substr(at, open - at));
        // NB: A ; ends an at-rule with no block (@import, @charset) that came before.
        if (auto semicolon = prelude.rfind(';'); semicolon != std::string::npos)
            prelude = trimmed(std::string_view(prelude).substr(semicolon + 1));
        auto body = css.substr(open + 1, close - open - 2 < css.size() ? close - open - 2 : 0);
        if (prelude.starts_with("@")) {
            for (std::string_view grouping : { "@media", "@supports", "@layer", "@container", "@-moz-document", "@document", "@scope" }) {
                if (prelude.starts_with(grouping)) {
                    collect_selectors(body, out, limit, nesting + 1);
                    break;
                }
            }
        } else if (!prelude.empty()) {
            size_t start = 0, parens = 0;
            for (size_t i = 0; i <= prelude.size(); ++i) {
                if (i < prelude.size() && (prelude[i] == '(' || prelude[i] == '['))
                    ++parens;
                else if (i < prelude.size() && (prelude[i] == ')' || prelude[i] == ']') && parens > 0)
                    --parens;
                if (i == prelude.size() || (prelude[i] == ',' && parens == 0)) {
                    auto selector = trimmed(std::string_view(prelude).substr(start, i - start));
                    if (!selector.empty() && std::find(out.begin(), out.end(), selector) == out.end() && out.size() < limit)
                        out.push_back(selector);
                    start = i + 1;
                }
            }
        }
        at = close;
    }
}

std::vector<std::string> css_rule_selectors(std::string_view css, size_t limit)
{
    std::string code;
    for (size_t i = 0; i < css.size(); ++i) {
        if (css[i] == '/' && i + 1 < css.size() && css[i + 1] == '*') {
            auto end = css.find("*/", i + 2);
            if (end == std::string_view::npos)
                break;
            i = end + 1;
            continue;
        }
        code += css[i];
    }
    std::vector<std::string> selectors;
    collect_selectors(code, selectors, limit, 0);
    return selectors;
}

std::string url_host(std::string_view url)
{
    auto scheme_end = url.find("://");
    if (scheme_end == std::string_view::npos)
        return {};
    auto scheme = url.substr(0, scheme_end);
    if (scheme != "http" && scheme != "https")
        return {};
    auto rest = url.substr(scheme_end + 3);
    auto host = rest.substr(0, rest.find_first_of("/?#"));
    if (auto at = host.rfind('@'); at != std::string_view::npos)
        host.remove_prefix(at + 1);
    if (!host.starts_with("[")) {
        if (auto colon = host.find(':'); colon != std::string_view::npos)
            host = host.substr(0, colon);
    }
    std::string result(host);
    for (auto& c : result) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return result;
}

std::string url_path_shape(std::string_view url)
{
    auto scheme_end = url.find("://");
    auto rest = scheme_end == std::string_view::npos ? url : url.substr(scheme_end + 3);
    auto path_start = rest.find('/');
    if (path_start == std::string_view::npos)
        return "/";
    auto path = rest.substr(path_start);
    path = path.substr(0, path.find_first_of("?#"));
    std::string shape;
    size_t start = 1;
    while (start <= path.size()) {
        auto end = path.find('/', start);
        if (end == std::string_view::npos)
            end = path.size();
        auto segment = path.substr(start, end - start);
        if (!segment.empty())
            shape += "/" + (is_param_segment(segment) ? std::string(":param") : std::string(segment));
        start = end + 1;
    }
    if (path.size() > 1 && path.back() == '/')
        shape += "/";
    return shape.empty() ? "/" : shape;
}

}
