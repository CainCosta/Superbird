/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageSnapshot.h>

#include <algorithm>

namespace Superbird::Ai {

PageTree::PageTree(std::vector<PageNode> nodes)
    : m_nodes(std::move(nodes))
{
    for (size_t index = 0; index < m_nodes.size(); ++index)
        m_index.emplace(m_nodes[index].id, index);
}

PageNode const* PageTree::find(int64_t id) const
{
    auto it = m_index.find(id);
    return it == m_index.end() ? nullptr : &m_nodes[it->second];
}

PageNode const* PageTree::root() const
{
    for (auto const& node : m_nodes) {
        if (node.parent_id < 0 || !find(node.parent_id))
            return &node;
    }
    return nullptr;
}

PageNode const* PageTree::focused() const
{
    for (auto const& node : m_nodes) {
        if (node.is_focused && node.role != "RootWebArea" && node.role != "document")
            return &node;
    }
    return nullptr;
}

std::string PageTree::ref_for(int64_t id)
{
    return "e" + std::to_string(id);
}

PageNode const* PageTree::find_ref(std::string_view ref) const
{
    if (ref.size() < 2 || ref[0] != 'e')
        return nullptr;
    int64_t id = 0;
    for (size_t index = 1; index < ref.size(); ++index) {
        if (ref[index] < '0' || ref[index] > '9' || id > INT64_MAX / 10 - 10)
            return nullptr;
        id = id * 10 + (ref[index] - '0');
    }
    return find(id);
}

std::optional<std::string> PageTree::why_cannot_type_into(PageNode const& node)
{
    if (node.is_password)
        return std::string(PASSWORD_FIELD_REFUSED);
    if (node.is_disabled)
        return std::string("That field is disabled.");
    if (!node.is_editable)
        return std::string("That element is not a text field.");
    return std::nullopt;
}

bool PageTree::is_actionable_role(std::string_view role)
{
    // NB: Cells, headers, scrollbars and separators are left out: the accessibility tree cannot tell whether the page
    //     makes them do anything.
    static constexpr std::string_view roles[] = {
        "button", "link", "textbox", "searchbox", "checkbox", "radio", "switch", "combobox", "listbox", "option",
        "menuitem", "menuitemcheckbox", "menuitemradio", "tab", "slider", "spinbutton", "treeitem"
    };
    for (auto candidate : roles) {
        if (candidate == role)
            return true;
    }
    return false;
}

static bool is_structure_only(PageNode const& node)
{
    return node.role.empty() || node.role == "generic" || node.role == "none" || node.role == "presentation" || node.role == "group";
}

static void append_quoted(std::string& out, std::string_view text)
{
    out += '"';
    for (char c : text) {
        if (c == '"')
            out += "\\\"";
        else if (c == '\n' || c == '\r' || c == '\t')
            out += ' ';
        else
            out += c;
    }
    out += '"';
}

static std::string collapse_whitespace(std::string_view text)
{
    std::string out;
    bool space = false;
    for (char c : text) {
        if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
            space = !out.empty();
            continue;
        }
        if (space)
            out += ' ';
        space = false;
        out += c;
    }
    return out;
}

// How deep a walk of the tree goes, and how many nodes it visits: a page can nest elements deeper than the stack has room
// for, and a tree whose ids point back up would never end.
static constexpr int MAX_WALK_DEPTH = 256;

std::string PageTree::outline(size_t limit) const
{
    std::string out;
    bool truncated = false;
    size_t visits = 0;

    auto emit = [&](auto&& self, PageNode const& node, int depth, int nesting) -> void {
        if (truncated)
            return;
        if (out.size() > limit || nesting > MAX_WALK_DEPTH || ++visits > m_nodes.size()) {
            truncated = true;
            return;
        }
        bool is_text = node.role == "text leaf";
        auto name = collapse_whitespace(node.name);
        int child_depth = depth;
        if (is_text) {
            if (!name.empty()) {
                out.append(static_cast<size_t>(depth) * 2, ' ');
                out += "- text ";
                append_quoted(out, name);
                out += '\n';
            }
        } else if (!is_structure_only(node) || !name.empty()) {
            out.append(static_cast<size_t>(depth) * 2, ' ');
            out += "- ";
            out += node.role.empty() ? "generic" : node.role;
            if (!name.empty()) {
                out += ' ';
                append_quoted(out, name);
            }
            if (node.heading_level > 0)
                out += " [level=" + std::to_string(node.heading_level) + "]";
            if (is_actionable_role(node.role) || node.is_editable)
                out += " [ref=" + ref_for(node.id) + "]";
            if (node.is_password) {
                // NB: Whatever the page's mask is, the AI is told only that the field is a password field.
                out += " [password field, value hidden]";
            } else if (!node.value.empty()) {
                out += " value=";
                append_quoted(out, collapse_whitespace(node.value));
            }
            if (!node.url.empty())
                out += " [href=" + node.url + "]";
            if (node.checked == PageNode::Checked::Checked)
                out += " [checked]";
            else if (node.checked == PageNode::Checked::Mixed)
                out += " [mixed]";
            if (node.is_selected)
                out += " [selected]";
            if (node.is_expanded)
                out += " [expanded]";
            if (node.is_collapsed)
                out += " [collapsed]";
            if (node.is_disabled)
                out += " [disabled]";
            if (node.is_focused)
                out += " [focused]";
            out += '\n';
            child_depth = depth + 1;
        }
        for (auto child_id : node.child_ids) {
            if (auto const* child = find(child_id))
                self(self, *child, child_depth, nesting + 1);
        }
    };

    if (auto const* top = root())
        emit(emit, *top, 0, 0);
    if (truncated)
        out += "[The page is longer than this outline. Use find_text or scroll to reach the rest.]\n";
    return out;
}

std::string PageTree::text(size_t limit) const
{
    std::string out;
    int64_t last_parent = -2;
    bool truncated = false;
    size_t visits = 0;

    auto walk = [&](auto&& self, PageNode const& node, int nesting) -> void {
        if (truncated)
            return;
        if (nesting > MAX_WALK_DEPTH || ++visits > m_nodes.size()) {
            truncated = true;
            return;
        }
        if (node.role == "text leaf") {
            auto text = collapse_whitespace(node.name);
            if (text.empty())
                return;
            if (out.size() + text.size() > limit) {
                truncated = true;
                return;
            }
            if (!out.empty())
                out += node.parent_id == last_parent ? ' ' : '\n';
            out += text;
            last_parent = node.parent_id;
            return;
        }
        for (auto child_id : node.child_ids) {
            if (auto const* child = find(child_id))
                self(self, *child, nesting + 1);
        }
    };
    if (auto const* top = root())
        walk(walk, *top, 0);
    if (truncated)
        out += "\n[The page has more text than this.]";
    return out;
}

static std::string lowercase(std::string_view text)
{
    std::string out(text);
    for (auto& c : out) {
        if (c >= 'A' && c <= 'Z')
            c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

std::vector<PageTree::Match> PageTree::find_text(std::string_view needle, size_t limit) const
{
    std::vector<Match> matches;
    if (needle.empty())
        return matches;
    auto wanted = lowercase(needle);
    for (auto const& node : m_nodes) {
        if (matches.size() >= limit)
            break;
        // NB: A password field's value is the page's mask and never searched, so the search cannot tell what a
        //     password holds.
        std::vector<std::string_view> candidates { node.name };
        if (node.role != "text leaf" && !node.is_password)
            candidates.push_back(node.value);
        for (auto candidate : candidates) {
            if (lowercase(candidate).find(wanted) == std::string::npos)
                continue;
            // The nearest element above with a ref.
            std::string ref;
            PageNode const* walker = &node;
            for (int steps = 0; walker && steps <= MAX_WALK_DEPTH; ++steps) {
                if (is_actionable_role(walker->role) || walker->is_editable) {
                    ref = ref_for(walker->id);
                    break;
                }
                walker = walker->parent_id >= 0 ? find(walker->parent_id) : nullptr;
            }
            auto text = collapse_whitespace(candidate);
            if (text.size() > 200)
                text = text.substr(0, 200) + "...";
            matches.push_back({ std::move(text), std::move(ref) });
            break;
        }
    }
    return matches;
}

bool PageTree::contains_text(std::string_view needle) const
{
    return !find_text(needle, 1).empty();
}

}
