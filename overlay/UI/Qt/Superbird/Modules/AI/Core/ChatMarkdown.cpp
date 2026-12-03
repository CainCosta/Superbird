/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include "ChatMarkdown.h"

#include <LibWeb/Superbird/Markdown.h>

#include <algorithm>
#include <optional>
#include <vector>

namespace Superbird::Ai {

namespace {

bool is_space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; }
bool is_alnum(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'); }
bool is_digit(char c) { return c >= '0' && c <= '9'; }

std::string_view trim(std::string_view text)
{
    while (!text.empty() && is_space(text.front()))
        text.remove_prefix(1);
    while (!text.empty() && is_space(text.back()))
        text.remove_suffix(1);
    return text;
}

// The lines of the text, without their ends. The last is the one still being written: empty when the text ends with a
// line end.
std::vector<std::string_view> split_lines(std::string_view text)
{
    std::vector<std::string_view> lines;
    size_t start = 0;
    while (true) {
        auto end = text.find('\n', start);
        if (end == std::string_view::npos) {
            lines.push_back(text.substr(start));
            return lines;
        }
        lines.push_back(text.substr(start, end - start));
        start = end + 1;
    }
}

struct Fence {
    char marker;
    size_t length;
};

std::optional<Fence> fence_marker(std::string_view line)
{
    size_t indent = 0;
    while (indent < line.size() && line[indent] == ' ')
        ++indent;
    if (indent > 3 || indent == line.size())
        return {};
    auto rest = line.substr(indent);
    auto marker = rest.front();
    if (marker != '`' && marker != '~')
        return {};
    size_t length = 0;
    while (length < rest.size() && rest[length] == marker)
        ++length;
    if (length < 3)
        return {};
    if (marker == '`' && rest.substr(length).find('`') != std::string_view::npos)
        return {};
    return Fence { marker, length };
}

bool closes_fence(std::string_view line, Fence const& fence)
{
    auto marker = fence_marker(line);
    if (!marker || marker->marker != fence.marker || marker->length < fence.length)
        return false;
    auto rest = trim(line);
    return rest.find_first_not_of(fence.marker) == std::string_view::npos;
}

bool starts_pipe_row(std::string_view line)
{
    auto text = trim(line);
    return !text.empty() && text.front() == '|';
}

// Skips a list marker, heading marker or quote marker at the start of a line, which starts a new block: emphasis does not
// reach across it. Returns how much was skipped, or nothing when the line just goes on with its paragraph.
std::optional<size_t> block_start_length(std::string_view line)
{
    size_t i = 0;
    while (i < line.size() && (line[i] == ' ' || line[i] == '\t'))
        ++i;
    auto at_space_or_end = [&](size_t j) { return j >= line.size() || line[j] == ' ' || line[j] == '\t'; };
    if (i < line.size() && (line[i] == '-' || line[i] == '*' || line[i] == '+') && at_space_or_end(i + 1))
        return i + 1;
    if (i < line.size() && is_digit(line[i])) {
        auto j = i;
        while (j < line.size() && is_digit(line[j]))
            ++j;
        if (j < line.size() && (line[j] == '.' || line[j] == ')') && at_space_or_end(j + 1))
            return j + 1;
    }
    if (i < line.size() && line[i] == '#') {
        auto j = i;
        while (j < line.size() && line[j] == '#')
            ++j;
        if (at_space_or_end(j))
            return j;
    }
    if (i < line.size() && line[i] == '>')
        return i + 1;
    return {};
}

void replace_all(std::string& text, std::string_view from, std::string_view to)
{
    size_t position = 0;
    while ((position = text.find(from, position)) != std::string::npos) {
        text.replace(position, from.size(), to);
        position += to.size();
    }
}

}

std::string settle_streaming(std::string_view markdown)
{
    auto lines = split_lines(markdown);
    auto const partial = lines.back();
    auto const partial_start = markdown.size() - partial.size();

    // Where the fences are, and where the last paragraph starts.
    std::optional<Fence> fence;
    size_t paragraph = 0;
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
        auto line = lines[i];
        if (fence) {
            if (closes_fence(line, *fence)) {
                fence.reset();
                paragraph = i + 1;
            }
            continue;
        }
        if (auto opened = fence_marker(line)) {
            fence = opened;
            continue;
        }
        if (trim(line).empty())
            paragraph = i + 1;
    }

    if (fence) {
        // NB: Inside a code block, a fence that closes it shows as code until its line ends.
        auto text = trim(partial);
        if (!text.empty() && text.find_first_not_of(fence->marker) == std::string_view::npos)
            return std::string(markdown.substr(0, partial_start));
        return std::string(markdown);
    }

    // A last line that would show its markers as text until it ends waits for the rest: only markers so far (a rule,
    // a setext underline, a list item or quote just begun), the start of a fence, or a table row.
    auto end = markdown.size();
    if (auto text = trim(partial); !text.empty()) {
        if (text.find_first_not_of("-=*_`~#>+ \t") == std::string_view::npos || text.starts_with("```") || text.starts_with("~~~") || text.front() == '|') {
            end = partial_start;
        }
    }
    // A table shows once its header has the row under it that makes it a table.
    if (end == partial_start || trim(partial).empty()) {
        size_t rows = 0;
        while (rows + paragraph < lines.size() - 1 && starts_pipe_row(lines[lines.size() - 2 - rows]))
            ++rows;
        if (rows == 1)
            end = static_cast<size_t>(lines[lines.size() - 2].data() - markdown.data());
    }
    auto body = markdown.substr(0, end);

    // What is open at the end of the last paragraph.
    struct Delimiter {
        char marker;
        size_t length;
    };
    std::vector<Delimiter> open;
    size_t code = 0;
    size_t code_at = 0;
    bool in_destination = false;
    // Where the open link's label starts and ends, so a link whose address is still arriving can show as its label.
    size_t label_at = 0;
    size_t destination_at = 0;
    std::vector<size_t> brackets;
    std::optional<size_t> dangling;
    for (size_t index = paragraph; index < lines.size(); ++index) {
        auto line = lines[index];
        auto line_start = static_cast<size_t>(line.data() - markdown.data());
        if (line_start >= end)
            break;
        line = line.substr(0, std::min(line.size(), end - line_start));
        // NB: A link's address ends with its line.
        in_destination = false;
        size_t i = 0;
        if (code == 0) {
            if (auto skip = block_start_length(line)) {
                open.clear();
                brackets.clear();
                in_destination = false;
                i = *skip;
            }
        }
        while (i < line.size()) {
            auto c = line[i];
            auto run_length = [&] {
                size_t n = 0;
                while (i + n < line.size() && line[i + n] == c)
                    ++n;
                return n;
            };
            if (code != 0) {
                if (c == '`') {
                    auto n = run_length();
                    if (n == code)
                        code = 0;
                    i += n;
                    continue;
                }
                ++i;
                continue;
            }
            if (in_destination) {
                if (c == ')' || is_space(c))
                    in_destination = false;
                ++i;
                continue;
            }
            if (c == '\\') {
                i += 2;
                continue;
            }
            if (c == '`') {
                code = run_length();
                code_at = line_start + i;
                i += code;
                continue;
            }
            if (c == '[') {
                brackets.push_back(line_start + i);
                ++i;
                continue;
            }
            if (c == ']') {
                if (!brackets.empty()) {
                    auto opened_at = brackets.back();
                    brackets.pop_back();
                    if (i + 1 < line.size() && line[i + 1] == '(') {
                        in_destination = true;
                        label_at = opened_at;
                        destination_at = line_start + i;
                        i += 2;
                        continue;
                    }
                }
                ++i;
                continue;
            }
            if (c == '*' || c == '_' || c == '~') {
                auto n = run_length();
                auto previous = i > 0 ? line[i - 1] : ' ';
                auto at_end = i + n >= line.size();
                auto next = at_end ? ' ' : line[i + n];
                auto run_at = line_start + i;
                i += n;
                if (c == '~' && n != 2)
                    continue;
                bool can_open = !at_end && !is_space(next);
                bool can_close = !is_space(previous);
                if (c == '_') {
                    can_open = can_open && !is_alnum(previous);
                    can_close = can_close && (at_end || !is_alnum(next));
                }
                if (can_close && !open.empty() && open.back().marker == c) {
                    if (n >= open.back().length)
                        open.pop_back();
                    else
                        open.back().length -= n;
                    continue;
                }
                if (can_open && (c != '*' || !is_alnum(previous))) {
                    open.push_back({ c, n });
                    continue;
                }
                // NB: A marker with nothing after it yet opens what comes next; until then it is left out.
                if (at_end && run_at + n == end && (i - n == 0 || is_space(previous)))
                    dangling = run_at;
                continue;
            }
            ++i;
        }
    }

    std::string out(body);
    if (code != 0 && code_at + code == out.size()) {
        out.resize(code_at);
        code = 0;
    } else if (dangling) {
        out.resize(*dangling);
    }
    // NB: A link whose address is still arriving shows as its label only, so it can't be clicked to a cut-off address.
    if (in_destination && destination_at < out.size()) {
        out.resize(destination_at);
        if (label_at > 0 && out[label_at - 1] == '!')
            out.erase(label_at - 1, 2);
        else
            out.erase(label_at, 1);
    }
    // Brackets that do not close yet, from the last, so the earlier places stay put.
    for (auto it = brackets.rbegin(); it != brackets.rend(); ++it) {
        if (*it >= out.size())
            continue;
        auto at = *it;
        if (at > 0 && out[at - 1] == '!')
            out.erase(at - 1, 2);
        else
            out.erase(at, 1);
    }

    if (code != 0 || in_destination || !open.empty()) {
        while (!out.empty() && is_space(out.back()))
            out.pop_back();
    }
    if (code != 0)
        out.append(code, '`');
    for (auto it = open.rbegin(); it != open.rend(); ++it)
        out.append(it->length, it->marker);
    return out;
}

std::string chat_markdown_html(std::string_view markdown, bool streaming, ChatMarkdownColors const& colors)
{
    Markdown::Options options;
    options.raw_html = false;
    options.images = false;
    options.front_matter = false;
    auto html = streaming ? Markdown::to_html(settle_streaming(markdown), options) : Markdown::to_html(markdown, options);

    // NB: Qt's rich text has no form controls, no <del>, no padding on blocks and no table borders by CSS alone.
    replace_all(html, "<input type=\"checkbox\" disabled=\"\" checked=\"\" /> ", "☑ ");
    replace_all(html, "<input type=\"checkbox\" disabled=\"\" /> ", "☐ ");
    replace_all(html, "<del>", "<s>");
    replace_all(html, "</del>", "</s>");
    // NB: Task boxes stand in for the bullet.
    replace_all(html, "<ul class=\"contains-task-list\">", "<ul style=\"list-style-type:none;\">");
    replace_all(html, "<ol class=\"contains-task-list\">", "<ol style=\"list-style-type:none;\">");
    // NB: Without a solid style, Qt draws the border as a bevel, half of which is lost on a light pane.
    replace_all(html, "<table>", "<table border=\"1\" cellspacing=\"0\" cellpadding=\"4\" style=\"border-collapse:collapse; border-style:solid; border-color:" + colors.rule + ";\">");
    // NB: A code block's last line end would show as an empty line in its box.
    replace_all(html, "\n</code></pre>", "</code></pre>");
    replace_all(html, "<pre>", "<table width=\"100%\" cellspacing=\"0\" cellpadding=\"8\" style=\"background-color:" + colors.code_background + ";\"><tr><td><pre>");
    replace_all(html, "</pre>", "</pre></td></tr></table>");
    return html;
}

}
