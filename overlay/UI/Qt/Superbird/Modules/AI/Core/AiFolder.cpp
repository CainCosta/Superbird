/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiFolder.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>

namespace Superbird::Ai {

// The first line of every file Superbird writes. A person who wants their own instructions removes it, and Superbird
// leaves the file alone from then on.
static constexpr std::string_view MANAGED_MARKER = "<!-- Written by Superbird, which keeps this file up to date. To keep your own version, delete this line. -->";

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

std::vector<std::string_view> const& instruction_file_names()
{
    static std::vector<std::string_view> const names { "AGENTS.md", "CLAUDE.md" };
    return names;
}

std::string const& agent_instructions()
{
    static std::string const text = std::string(MANAGED_MARKER) + R"(

# Superbird AI folder

You are an agent running inside Superbird, a web browser. This folder is yours: you start in it, and you keep here
whatever you make or want to remember. The person can open it from the AI pane, and choose another folder in
Settings, Superbird, AI.

## Layout

- `notes/`: what you learn about the person, their sites and their preferences. Read it when you start; keep it short
  and up to date, one file per subject.
- `themes/` and `scripts/`: drafts of site themes (UserCSS) and user scripts (==UserScript==) while you work on them.
  A draft here does nothing in the browser; save it with `save_theme` or `save_script` when it is ready.
- `downloads/` and `scratch/`: files you fetch or produce along the way. Clean up what you no longer need.

Make a folder when you first need it.

## The browser

You reach the browser through the `superbird` MCP server. Its tools read and act on the person's tabs: `list_tabs`,
`read_page`, `page_text`, `screenshot`, `find_text`, `open_tab`, `navigate`, `click`, `click_at`, `drag`, `type`,
`press_key`, `select_option`, `scroll`, `wait_for` and more. Elements you can use carry a ref such as `e42` in
`read_page`. For debugging there are `console_logs`, `network_log`, `cookies`, `storage`, `get_html`, `layout`,
`accessibility_audit` and `evaluate` (JavaScript, refused on pages with a password field).

- You do not need permission for anything in the browser. Everything you do there can be seen and undone, so act
  and then tell the person what you did.
- Password fields, private windows and the browser's own pages are out of your reach. When a site needs a sign-in,
  ask the person to sign in themselves.

)" + std::string(where_to_work_guide()) + R"(

## Fixing sites

Looking into why a site misbehaves is read-only: read the page, its elements and their styles (`inspect_page`,
`computed_style`, `layout`, `screenshot`), its console and its requests, then report what you found. To change how a
site looks or works, make a theme (or a script, only for what CSS cannot do) rather than changing the page by hand:

1. Read the guide first: `site_guide` with topic `make-a-theme` or `make-a-script`.
2. On a site you do not know, call `survey_site` to learn its kinds of pages before you choose how far the change
   reaches: one page, a host or section, one shape of address (a regexp() pinned to the host), or the whole domain.
3. Try it on the open tab with `try_theme` or `try_script`, check the result with `screenshot`, then `end_try`.
4. Call `check_scope` with the file and a few addresses, then save it with `save_theme` or `save_script`. Saving
   takes effect at once; the person can switch it off or restore an earlier version in Themes and Scripts
   (about:customizations). Tell them in one line how far it reaches.
5. When the look is a matter of taste, such as dark mode or a new palette, offer versions instead of saving one:
   `offer_theme_options` shows them as cards in the AI pane, pointing at a card shows it on the page, and only the
   one the person clicks is saved. Offer 2 unless they ask for more.

Never edit a theme or script the person made (its made_by does not start with ai:); make your own beside it. Write
its purpose, scope and reason in @description. Keep each to the least that does the job, and never read, copy or send
what the person types into forms, their cookies or their tokens.
)";
    return text;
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
