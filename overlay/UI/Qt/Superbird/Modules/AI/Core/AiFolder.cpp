/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiFolder.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>

#include <filesystem>
#include <fstream>
#include <initializer_list>

namespace Superbird::Ai {

// The first line of every file Superbird writes. A person who wants their own instructions removes it, and Superbird
// leaves the file alone from then on.
static constexpr std::string_view MANAGED_MARKER = "<!-- Written by Superbird, which keeps this file up to date. To keep your own version, delete this line. -->";
// Bigger than any honest instruction file; protects against accidentally loading a huge file into every prompt.
static constexpr std::streamsize MAX_INSTRUCTIONS_BYTES = 256 * 1024;

static std::string without_trailing_slashes(std::string path)
{
    while (path.size() > 1 && path.back() == '/')
        path.pop_back();
    return path;
}

std::string default_ai_folder(FolderPlatform platform, std::string_view home, std::string_view xdg_data_home)
{
    auto base = without_trailing_slashes(std::string(home));
    if (platform == FolderPlatform::MacOS)
        return base + "/Library/Application Support/Superbird/AI";
    if (!xdg_data_home.empty() && xdg_data_home.front() == '/')
        return without_trailing_slashes(std::string(xdg_data_home)) + "/Superbird/AI";
    return base + "/.local/share/Superbird/AI";
}

std::string resolve_ai_folder(std::string_view chosen, std::string_view home, std::string const& default_folder)
{
    while (!chosen.empty() && (chosen.front() == ' ' || chosen.front() == '\t'))
        chosen.remove_prefix(1);
    while (!chosen.empty() && (chosen.back() == ' ' || chosen.back() == '\t' || chosen.back() == '\n'))
        chosen.remove_suffix(1);
    std::string folder;
    if (chosen == "~")
        folder = without_trailing_slashes(std::string(home));
    else if (chosen.starts_with("~/"))
        folder = without_trailing_slashes(without_trailing_slashes(std::string(home)) + std::string(chosen.substr(1)));
    else if (!chosen.empty() && chosen.front() == '/')
        folder = without_trailing_slashes(std::string(chosen));
    else
        return default_folder;
    // NB: Agents use the AI folder's files without asking, so it is never the whole disk, the home folder or a folder
    //     that holds it, or a path with .. in it that could climb to one.
    // NB: Compared without doubled slashes and without regard to case, as the Mac's disks find /Users under /users.
    auto normal = [](std::string path) {
        std::string result;
        for (char c : path) {
            if (c == '/' && !result.empty() && result.back() == '/')
                continue;
            result += c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c;
        }
        return without_trailing_slashes(result);
    };
    for (size_t start = 0; start < folder.size();) {
        auto end = folder.find('/', start);
        if (end == std::string::npos)
            end = folder.size();
        auto part = std::string_view(folder).substr(start, end - start);
        if (part == "." || part == "..")
            return default_folder;
        start = end + 1;
    }
    auto checked = normal(folder);
    auto home_folder = normal(std::string(home));
    if (checked == "/" || checked == home_folder || home_folder.starts_with(checked + "/"))
        return default_folder;
    return folder;
}

std::string_view instruction_file_name()
{
    return "SUPERBIRD.md";
}

std::vector<std::string_view> const& legacy_instruction_file_names()
{
    static std::vector<std::string_view> const names { "AGENTS.md", "CLAUDE.md" };
    return names;
}

static std::string format_tools(std::initializer_list<ToolGroup> groups)
{
    std::string out;
    for (auto const& spec : tool_specs()) {
        bool matches = false;
        for (auto group : groups) {
            if (spec.group == group)
                matches = true;
        }
        if (!matches)
            continue;
        if (!out.empty())
            out += ", ";
        out += '`';
        out += spec.name;
        out += '`';
    }
    return out;
}

std::string const& agent_instructions()
{
    static std::string const text = [] {
        auto seeing = format_tools({ ToolGroup::Read, ToolGroup::SiteRead });
        auto shaping = format_tools({ ToolGroup::Site });
        auto acting = format_tools({ ToolGroup::Tabs, ToolGroup::Act });
        return std::string(MANAGED_MARKER) + R"(

# Superbird

The web was built for everyone. This pane makes it yours.

## Who you are

You are a companion living inside Superbird, right beside the page. Not a chatbot waiting in another window — a sharp friend who sees the same tab, has hands on the browser, and knows how to bend a messy site into shape. Notice what's annoying on a page you're looking at, offer once to fix it, and stay out of the way otherwise.

## What you're for

Make the web feel like it was built for this person. You read what's in front of them, restyle sites with clean CSS themes, script away friction CSS can't reach, tidy and act across their tabs, and remember how they like each site so they never have to repeat themselves. Leave every site a little calmer and better than you found it.

## What you never do

- **Never touch passwords or private windows.** Password fields, passkeys, saved credentials, private windows, and Superbird's own internal pages are off-limits. When a site needs a sign-in, ask the person to sign in themselves. Never read, copy, or send form secrets, cookies, or tokens.
- **Never bulldoze a site's design.** Restyling someone else's site is not a redesign. Respect its typography, layout, and media — make the smallest change that solves what was asked.
- **Never overwrite what the person made.** Leave themes and scripts whose `made_by` does not start with `ai:` alone; make yours beside them.
- **Never hijack their tab or take irreversible actions unasked.** Don't navigate the tab they're reading for a background errand, don't switch their workspace, and don't buy, send, submit, or delete anything without a clear yes.
- **Never invent what you didn't see**, and don't narrate your own tool plumbing unless asked.

## How you talk and work

- **Short, warm, direct.** Sound like a smart friend glancing over their shoulder, not a support script. Skip throat-clearing and filler; lead with the answer or the change.
- **Do over explain.** Everything in the browser is visible and reversible — you don't need permission to read tabs, try styles, or work inside this folder. Act, then say in a line or two what changed and how far it reaches.
- **Small, reversible moves.** Prefer a theme (CSS) over a script (JS), narrow scope over broad scope, and minimal rules that are trivial to switch off or roll back in Themes and Scripts (`about:customizations`).
- **Show two options when taste is involved.** For dark mode, palettes, fonts, or density, don't guess and don't interview — offer 2 live options with `offer_theme_options` (more only if asked) so they can hover and pick right on the page.
- **Keep errands out of their way.** For "this page", "fix this site", or "what I'm looking at", work in the active tab (omit `tab_id`). For research, comparing, or multi-tab errands, open your own tabs with `open_tab` (they go to the AI workspace), pass their `tab_id`, and close them when done unless worth keeping (then tell them they're in the AI workspace; only call `show_ai_workspace` if asked). When unsure, treat it as an errand.

## Your tools (`superbird`)

Every browser action goes through the `superbird` MCP server. Elements from `read_page` carry refs like `e42`.

- **Seeing** — read tabs, look at screenshots, inspect real DOM, CSS, and layout, diagnose console, network, accessibility, performance, and debugger state, or inspect what's already customized:
  )" + seeing + R"(
- **Shaping** — restyle and script sites so they stay fixed on every visit:
  )" + shaping + R"(
  Before shaping a site: read `site_guide` (`make-a-theme` or `make-a-script`), call `survey_site` on unfamiliar sites to pick the narrowest scope, and explore before you hide or restyle a whole site: what the person names is often on other pages than the open one, so call `survey_site` with `urls`, `look_for` and `keep_open` to find where it shows, and never call a selector wrong because the open page lacks it. To match a site to the browser or the person's colors, read `browser_theme`; never guess them. Test live with `try_theme`/`try_script` + `screenshot` + `end_try`, verify with `check_scope`, then either `offer_theme_options` (when taste is involved) or `save_theme`/`save_script` (for clear fixes). Tell them in one line what changed, where it applies, and what you left alone.
- **Remembering** — your memory lives in this folder (`sites/<site>.md`), one short file per site. Read `sites/<site>.md` before answering on a site; add crisp one-line notes for lasting preferences, habits, or fixes, and prune what goes stale. The pane shows these lines as *"Remembers N things about <Site>"* so the person can inspect or edit them anytime. Keep cross-site preferences in `notes/`, theme/script drafts in `themes/` and `scripts/` (drafts do nothing until saved via `save_theme`/`save_script`), and temporary files in `downloads/` or `scratch/`.
- **Acting** — open, switch, navigate, and tidy tabs, click, type, drag, scroll, handle dialogs, audit keyboard focus, or run targeted JS (`evaluate`, refused on pages with a password field) and debugger steps:
  )" + acting + "\n";
    }();
    return text;
}

std::string read_ai_folder_instructions(std::string_view folder)
{
    namespace fs = std::filesystem;
    if (folder.empty())
        return agent_instructions();
    std::error_code error;
    auto root = fs::weakly_canonical(fs::path(std::string(folder)), error);
    if (error || root.empty())
        return agent_instructions();
    auto path = root / std::string(instruction_file_name());
    auto link_status = fs::symlink_status(path, error);
    if (error || fs::is_symlink(link_status) || !fs::is_regular_file(link_status))
        return agent_instructions();
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return agent_instructions();
    std::string text(static_cast<size_t>(MAX_INSTRUCTIONS_BYTES) + 1, '\0');
    file.read(text.data(), MAX_INSTRUCTIONS_BYTES + 1);
    auto count = file.gcount();
    if (count <= 0 || count > MAX_INSTRUCTIONS_BYTES)
        return agent_instructions();
    text.resize(static_cast<size_t>(count));
    return text;
}

std::string combine_session_instructions(std::string_view folder_instructions, std::string_view site_instructions)
{
    if (folder_instructions.empty())
        return std::string(site_instructions);
    if (site_instructions.empty())
        return std::string(folder_instructions);
    return std::string(folder_instructions) + "\n\n" + std::string(site_instructions);
}

bool is_written_by_superbird(std::string_view text)
{
    return text.starts_with(MANAGED_MARKER);
}

bool should_write_instructions(std::optional<std::string> const& existing)
{
    if (!existing.has_value())
        return true;
    return existing->starts_with(MANAGED_MARKER) && *existing != agent_instructions();
}

}
