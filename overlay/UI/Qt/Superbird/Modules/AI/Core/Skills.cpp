/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>

using namespace std::string_view_literals;

namespace Superbird::Ai {

// NB: Keep these equal to Skills/*.SKILL.md; TestAi compares them.
static constexpr std::string_view MAKE_A_THEME_MARKDOWN = R"SKILL(---
name: make-a-theme
description: Make a per-site theme for the Superbird browser: restyle a website with CSS the person keeps and Superbird applies every visit. Use when the person asks to change how a site looks (dark mode, bigger text, hide a banner, different colors or fonts).
---

# Make a theme for a site

A theme is a UserCSS file: CSS with a small header, the same format the Stylus extension uses. Superbird keeps it, applies it to every normal-window tab whose address matches, and puts it after the page's own styles, so it wins ties without `!important`.

## Steps

1. Call `list_customizations` with the site's address in `url`. If a theme for the site exists and you made it, call `get_customization` and change it with `save_theme` and its `id`, unless the change is one the person would switch off on its own (see below).
2. Look at the page. Call `inspect_page` (give a `selector` to look inside one part) to learn real tags, ids and classes. Call `computed_style` on an element to see the colors, fonts and sizes it has now. Never guess class names; pages change them often, so prefer stable ones (ids, semantic tags, `[data-*]`, `[aria-*]`).
3. Write the theme and call `try_theme` with the whole file. It applies to the open tab at once and is never saved. Use `screenshot` to look at the result, change the file and call `try_theme` again until it is right.
4. Call `check_scope` with the file and a few addresses, call `end_try`, then `save_theme` with the final file. Themes save without asking. Tell the person what you saved and that they can switch it off or restore an earlier version in Themes and Scripts (about:customizations).

## Choosing what to make, and how far it reaches

- **Kind of work.** Finding out why a site misbehaves is read-only: read, inspect and report what you found, and change nothing unless asked. To change a site, make a theme first; make a script only for what CSS cannot do.
- **New or edit.** Ask: would the person want to switch this off on its own? If so, make a new one; if it belongs with one that exists (same site, same purpose), edit that one with its `id`. Never edit a theme or script the person made: one whose `made_by` in `list_customizations` does not start with `ai:`. Make your own beside it instead.
- **How far it reaches.** Pick the narrowest step of this ladder that does the job:
  1. `url("https://example.com/page")`: one page.
  2. `url-prefix("https://example.com/")` for the host only, or `url-prefix("https://example.com/docs/")` for a section.
  3. A `regexp()` pinned to one host, such as `regexp("^https://example\\.com/products/\\d+$")`, for one shape of address on a site of many pages. It must start with `^https://` and the host with escaped dots, and have no `|` outside parentheses.
  4. `domain("example.com")`: the site and every subdomain, only when `survey_site` shows the subdomains share the same chrome.
  Call `survey_site` on a site you do not know: it samples its pages, groups their addresses into shapes such as `/products/:param`, and tells which shapes share a layout.
- **Single-page apps.** On a site that changes pages without loading them, scope by host or domain and narrow inside the CSS with layout anchors: classes on `body` or `html`, landmark ids, `:has()`. A script `@match`es the host and checks `location` again when the app navigates (listen for `popstate`, or watch the title or main element).
- **Say what it is.** Put the purpose, the scope and why in `@description`, such as `Hides the promo bar on product pages (example.com/products/*): it covers the price`.
- **Check before you save.** Call `check_scope` with the file and a few addresses or open tabs: it tells which run it, and how many elements each of a theme's selectors finds. Then tell the person how far it reaches, in one line.

## File format

```css
/* ==UserStyle==
@name        Calmer Example
@namespace   superbird.example
@version     1.0.0
@description Softer colors for example.com
@author      Claude
==/UserStyle== */

@-moz-document domain("example.com") {
    body { background: #1b1b1f; color: #e6e6e6; }
    a { color: #8ab4f8; }
}
```

- `@name` is required. `@namespace` and `@name` together identify the theme. To change a theme you kept, pass its `id` to save_theme, which keeps the old version; saving a new file with the name of a kept one is refused.
- Put every rule inside `@-moz-document` with `url("...")`, `url-prefix("https://example.com/app/")`, a host-pinned `regexp("^https://example\\.com/...")` or `domain("example.com")`, each naming its site (see the ladder above). List several, separated by commas, to cover a few. A theme you make must name its sites: one with no `@-moz-document`, a `regexp()` not pinned to one host, or a condition such as `domain("com")` or `url-prefix("https://")` is refused.
- A theme you make loads nothing from the network: `url()` only with a `data:` address, and no `@import`, `@font-face` or `image-set()`. CSS escapes outside strings are refused too.
- Only http and https pages are touched. Superbird's own pages, local files and Reader View never get themes. Private windows get them only if the person turned that on.

## Good practice

- Change the least that does the job. Do not hide things the person did not ask about.
- Do not use `!important`; it is not needed.
- Use `color-scheme: dark` and CSS variables the page already has when it has them.
- Keep text readable: check contrast of the colors you choose.
- Never try to hide or style password fields to make them look like text.

## Limits

Themes are CSS only. They cannot run code, read the page or load other sites' data. If the person wants behavior (click, rewrite, fetch), use the make-a-script skill.
)SKILL"sv;

static constexpr std::string_view MAKE_A_SCRIPT_MARKDOWN = R"SKILL(---
name: make-a-script
description: Make a per-site user script for the Superbird browser: JavaScript the person keeps and Superbird runs on matching pages. Use when the person asks to change what a website does (auto-click, expand, rewrite text, add a button, remove an element that CSS cannot).
---

# Make a user script for a site

A user script is a JavaScript file with the standard `==UserScript==` header Tampermonkey and Greasemonkey use. Superbird keeps it and runs it in the page's own JavaScript, at the moment the header asks for, on every normal-window tab whose address matches. Saves take effect right away and every one shows in Themes and Scripts, so tell the person what you saved.

## Steps

1. If CSS alone can do it, use the make-a-theme skill instead: it is safer and cannot run code.
2. Call `list_customizations` with the site's address in `url`. If a script for the site exists and you made it, call `get_customization` and update it with `save_script` and its `id` (see below on new or edit).
3. Learn the page. Call `inspect_page` and `computed_style` for real selectors; do not guess class names.
4. Write the script and call `try_script` with the whole file. It runs on the open tab, then the tab reloads so it runs from the start. It is never saved. Use `read_page`, `page_text` or `screenshot` to check the result and call `try_script` again with fixes. `try_script` refuses a page that has a password field.
5. Call `check_scope` with the file and a few addresses, call `end_try` (the tab reloads without the script), then `save_script`. It saves without asking; tell the person what the script does and that they can switch it off in Themes and Scripts.

## Choosing what to make, and how far it reaches

- **Kind of work.** Finding out why a site misbehaves is read-only: read, inspect and report what you found, and change nothing unless asked. To change a site, make a theme first; make a script only for what CSS cannot do.
- **New or edit.** Ask: would the person want to switch this off on its own? If so, make a new one; if it belongs with one that exists (same site, same purpose), edit that one with its `id`. Never edit a theme or script the person made: one whose `made_by` in `list_customizations` does not start with `ai:`. Make your own beside it instead.
- **How far it reaches.** Pick the narrowest step of this ladder that does the job:
  1. `url("https://example.com/page")`: one page.
  2. `url-prefix("https://example.com/")` for the host only, or `url-prefix("https://example.com/docs/")` for a section.
  3. A `regexp()` pinned to one host, such as `regexp("^https://example\\.com/products/\\d+$")`, for one shape of address on a site of many pages. It must start with `^https://` and the host with escaped dots, and have no `|` outside parentheses.
  4. `domain("example.com")`: the site and every subdomain, only when `survey_site` shows the subdomains share the same chrome.
  Call `survey_site` on a site you do not know: it samples its pages, groups their addresses into shapes such as `/products/:param`, and tells which shapes share a layout.
- **Single-page apps.** On a site that changes pages without loading them, scope by host or domain and narrow inside the CSS with layout anchors: classes on `body` or `html`, landmark ids, `:has()`. A script `@match`es the host and checks `location` again when the app navigates (listen for `popstate`, or watch the title or main element).
- **Say what it is.** Put the purpose, the scope and why in `@description`, such as `Hides the promo bar on product pages (example.com/products/*): it covers the price`.
- **Check before you save.** Call `check_scope` with the file and a few addresses or open tabs: it tells which run it, and how many elements each of a theme's selectors finds. Then tell the person how far it reaches, in one line.

## File format

```js
// ==UserScript==
// @name         Expand all comments
// @namespace    superbird.example
// @version      1.0.0
// @description  Opens every collapsed comment on example.com
// @author       Claude
// @match        https://example.com/posts/*
// @run-at       document-idle
// ==/UserScript==

(function () {
    'use strict';
    document.querySelectorAll('.comment.collapsed .toggle').forEach(button => button.click());
})();
```

- `@name` is required. `@name` with `@namespace` identifies the script. To change a script you kept, pass its `id` to save_script, which keeps the old version (a script the person made or last changed is theirs, and is not replaced); saving a new file with the name of a kept one is refused.
- `@match` (and `@exclude-match` or `@exclude` to leave pages out) says where it runs. Make it as narrow as the job allows. Name each site with `@match` (`https://example.com/*` or `*://*.example.com/*`): Superbird refuses to save, or switch on, a script with an `@include`, a regular expression, or a `@match` that could take any site, such as `*://*/*` or `*://*.co.uk/*`.
- `@run-at` is `document-start`, `document-end` or `document-idle` (the default).
- `@require` loads a library from an https address on the internet (not this computer or its local network) while you try a script, but a script you save has none: put the code it needs in the script itself. `GM_addStyle(css)` adds a style and `GM_info` describes the script. Nothing else from the Greasemonkey API exists: no `GM_xmlhttpRequest`, saved values or menu commands. A script that needs them is refused with a reason.
- Scripts run in the page's own JavaScript, as `@grant none` scripts do, so the page can see them and they see the page's variables. Wrap the code in a function so your names do not clash with the page's.
- Only http and https pages run scripts. Never in private windows, Superbird's own pages, local files or Reader View.

## Safety

- Never read, copy, send or change password fields, cookies, tokens or form contents the person did not ask about. A script is code the person keeps running every visit; keep it small and readable.
- Do not add network calls the person did not ask for, and do not load a library from an address you cannot name a reason for.
- Say in plain words, before saving, what the script does and on which sites.
- You can switch a saved item off with `set_enabled`, and switch a theme back on; only the person switches a script on, in Themes and Scripts. You cannot delete either.
)SKILL"sv;

static constexpr std::string_view OVERVIEW = R"SKILL(Superbird keeps per-site themes (CSS) and user scripts (JavaScript) and applies them every time the person visits a matching site. Two skills explain how to make them well; read the one that fits before you start:
- make-a-theme: restyle a site. Themes save without asking.
- make-a-script: change what a site does, when CSS cannot. A saved script runs right away; the person can switch it off in Themes and Scripts.
Debugging a site is read-only: report what you find. To change one, a theme first, a script only for what CSS cannot do. Never edit one the person made (made_by not ai:). Keep each to the narrowest scope: url() for a page, url-prefix() for a host or section, a host-pinned regexp() for an address shape, domain() only when survey_site shows the subdomains share their chrome. Run check_scope before saving and tell the person how far it reaches.
Call site_guide with topic "make-a-theme" or "make-a-script" for the full text. The tools: list_customizations and get_customization read what is kept; inspect_page and computed_style show a page's real elements and styles; try_theme and try_script run a draft on the open tab without saving; end_try ends the draft; save_theme and save_script keep the final file; set_enabled switches an item on or off; survey_site samples a site's pages and check_scope tells where a file would run. You can never delete one. Passwords, private windows and Superbird's own pages stay out of reach.)SKILL"sv;

std::vector<Skill> const& skills()
{
    static std::vector<Skill> const all = {
        { "make-a-theme", "Restyle a website with a per-site theme the person keeps.", MAKE_A_THEME_MARKDOWN },
        { "make-a-script", "Change what a website does with a per-site user script the person keeps.", MAKE_A_SCRIPT_MARKDOWN },
    };
    return all;
}

Skill const* find_skill(std::string_view name)
{
    for (auto const& skill : skills()) {
        if (skill.name == name)
            return &skill;
    }
    return nullptr;
}

std::string_view where_to_work_guide()
{
    return R"(## Where to work

First tell which of two kinds of request the person made:

- About what they are looking at: "this page", "this tab", "what I'm looking at", "fix this site", "fill this in",
  "why does this look wrong". Work in the tab showing in the front window: leave tab_id out, and do not open tabs.
- An errand: research, comparing, looking things up, buying lists, multi-step tasks, anything that needs new tabs or
  would take a tab away from the page it shows. Open your own tabs with open_tab, which puts them in the AI workspace,
  out of the person's way, and pass the tab_id it returns to every later call. Tabs a page opens from yours join it.

Never take the person's current tab to another page for an errand, and never switch their workspace: they may be
reading or typing. Close your tabs when you are done, unless what they show is worth keeping; then say which tab
holds it, and that they can see it in the AI workspace (show_ai_workspace switches there, only when they ask).
When unsure which kind a request is, treat it as an errand and say what you opened.)";
}

std::string_view site_overview()
{
    return OVERVIEW;
}

std::string site_guide_text(std::string_view topic)
{
    if (topic.empty() || topic == "overview")
        return std::string(OVERVIEW);
    std::string dashed(topic);
    for (auto& character : dashed) {
        if (character == '_')
            character = '-';
    }
    if (auto const* skill = find_skill(dashed))
        return std::string(skill->markdown);
    return {};
}

}
