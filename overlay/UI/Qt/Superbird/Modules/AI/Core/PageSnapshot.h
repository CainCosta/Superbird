/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Superbird::Ai {

// One element of a page as the accessibility tree gives it, with only what the AI tools read.
struct PageNode {
    int64_t id { 0 };
    int64_t parent_id { -1 };
    std::vector<int64_t> child_ids;
    std::string role;
    std::string name;
    std::string value;
    std::string url;
    // Where the element is, in CSS pixels from the top left of the page's window.
    int x { 0 };
    int y { 0 };
    int width { 0 };
    int height { 0 };
    int heading_level { 0 };
    bool is_focused { false };
    bool is_disabled { false };
    bool is_editable { false };
    bool is_password { false };
    bool is_selected { false };
    bool is_multi_line { false };
    enum class Checked : uint8_t { NotApplicable, Unchecked, Checked, Mixed };
    Checked checked { Checked::NotApplicable };
    bool is_expanded { false };
    bool is_collapsed { false };
};

class PageTree {
public:
    explicit PageTree(std::vector<PageNode>);

    PageNode const* find(int64_t id) const;
    PageNode const* root() const;
    PageNode const* focused() const;
    std::vector<PageNode> const& nodes() const { return m_nodes; }

    // The ref an AI uses for an element, and the element a ref names, if it still exists.
    static std::string ref_for(int64_t id);
    PageNode const* find_ref(std::string_view ref) const;

    // Whether a tool may type into this element, and the words for why not.
    static std::optional<std::string> why_cannot_type_into(PageNode const&);

    // The page as an outline, cut off with a note when it is longer than the limit.
    std::string outline(size_t limit = 80'000) const;
    // The text of the page, a line to each block, cut off with a note when it is longer than the limit.
    std::string text(size_t limit = 100'000) const;

    struct Match {
        std::string text;
        std::string ref;
    };
    // Where text shows on the page, ignoring case: the text around it and the ref of the element it belongs to, or of
    // the nearest one above it that an AI can use.
    std::vector<Match> find_text(std::string_view needle, size_t limit = 20) const;
    bool contains_text(std::string_view needle) const;

    // Whether the role names an element an AI can act on, which then gets a ref.
    static bool is_actionable_role(std::string_view role);

private:
    std::vector<PageNode> m_nodes;
    std::unordered_map<int64_t, size_t> m_index;
};

}
