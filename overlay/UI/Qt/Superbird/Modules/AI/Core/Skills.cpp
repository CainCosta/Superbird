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
2. Look at the page. When the ask is about the whole site, or what the person names is not on the open page, explore the site first (see "Explore the site, not only the page"). Call `inspect_page` (give a `selector` to look inside one part) to learn real tags, ids and classes. Call `computed_style` on an element to see the colors, fonts and sizes it has now. Never guess class names; pages change them often, so prefer stable ones (ids, semantic tags, `[data-*]`, `[aria-*]`).
3. Write the theme and call `try_theme` with the whole file. It applies to the open tab at once and is never saved. Use `screenshot` to look at the result, change the file and call `try_theme` again until it is right.
4. Call `check_scope` with the file and a few addresses, call `end_try`, then `save_theme` with the final file. Themes save without asking. Tell the person what you saved and that they can switch it off or restore an earlier version in Themes and Scripts (about:customizations).
5. When the look is a matter of taste, offer versions instead of saving one; see "Offer versions to compare" below.

## Explore the site, not only the page

The open page is one page of the site. What the person wants hidden or restyled is often somewhere else: YouTube's Shorts shelf is on the home page and in search results, not on a video. Never decide something is not there, or that a selector is wrong, from the open page alone.

- For "hide X", and for a restyle of the whole site, call `survey_site` with `keep_open: true`. Give `urls` for pages where the thing should show (the home page, a search result, a profile, a video) and `look_for` with the selectors you think it has. It opens the pages in the AI workspace and tells, for each page, how many elements each selector finds.
- Where a selector finds nothing anywhere, look for the thing on the kept-open tabs with `find_text` and `inspect_page`, and fix the selector. Some things show only further down, after the page loads more, or when signed in; `scroll` a kept-open tab and look again before you give up. If it truly is not on any page, tell the person what you looked at.
- Themes and scripts people share for the site (userstyles.org, Greasy Fork, uBlock Origin filter lists on GitHub) are a good place to find selectors, when you can search the web. They go stale, so treat what you find as a guess to check on the kept-open tabs, never as the answer.
- Write the selectors for the site, not for what shows right now. A rule that matches nothing on the open page is fine when it matches on the pages where the thing shows; CSS applies whenever the element appears, even when the site builds it later.
- Try the theme with `try_theme`: it shows on every open tab it matches, and says which. Look at each with `screenshot`, and call `check_scope` with their `tab_ids` to see what each selector finds on each page. Then close the tabs you opened with `close_tab`.
- For a small change to something on the open page, skip the tour; it only makes the person wait.

## Match the browser

When the person asks to match a site to the browser, to their colors or to their theme, call `browser_theme`. It tells whether Superbird is light or dark, which color theme they picked, the accent, and `site_roles`: the color for the site's background, surfaces, raised surfaces, borders, text, muted text, links, buttons and hover. Use those colors by role; do not take colors from a screenshot of the browser.

- Follow its appearance. When it is dark and the site has its own dark mode, turn that on and point the site's color variables at the roles; otherwise follow "Dark mode, step by step" below with the roles as the palette. When it is light, keep the site light and use the roles for surfaces, links and buttons.
- The accent goes on links, buttons, focus rings, selection and the site's own accent color. Keep brand logos, images and media as they are.
- Check contrast as always: `accent_contrast_on_background` tells whether the accent reads as link text; if it is under 4.5, use it for fills and borders and give links a shade of it that reaches 4.5:1.
- It is a matter of taste, so offer two versions with `offer_theme_options`, such as a light tint (accent and surfaces only) and a full match (every role).

## Offer versions to compare

Some asks have more than one good answer, and the person can only tell which they like by seeing it. Dark mode is the usual one: a soft dark gray and a true black both work, and people differ. For those, let the person choose on the page instead of guessing:

- Call `offer_theme_options` with the whole UserCSS file of each version in `options`, and a short `labels` entry for each, such as `Soft dark` and `True black`. Superbird shows them as cards in the AI pane. Pointing at a card shows that version on the open tab; moving away puts the page back; clicking one saves it as the theme, by the same rules as `save_theme`. Nothing is saved until they click, and only the one they pick.
- Offer 2 by default. If the person asks for more ("give me 5 variations"), offer that many, up to 8.
- Make the versions differ in one clear way the labels name (background depth, contrast, accent hue, text size), and follow every rule in this skill in each one. They may share one `@name`, since only one is kept. To change a theme you made, pass its `id`; the picked version replaces it.
- Check each version with `try_theme` and `screenshot` first, then call `end_try` and offer them.
- After the call, end your turn with one sentence on how the versions differ. The person's pick comes back as their next message: the option's number, counted from 1 in the order of `options`, and the saved theme's id. If they ask for changes instead, offer new versions. If they turn all of them down, their message says so and nothing was saved; ask what to change.
- Use it for looks that are a matter of taste: dark mode, a palette, a font, density. Do not use it for a fix with one right answer, such as hiding a banner or making text bigger by an amount they named; save that one directly.
- It works only for agents running in Superbird's AI pane. Anywhere else the tool says so; then try each version, describe them, and let the person choose in words.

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
@description Dark colors for example.com
@author      Claude
==/UserStyle== */

@-moz-document domain("example.com") {
    :root {
        color-scheme: dark;
        --bg: #1b1b1f;
        --surface: #242429;
        --border: #3a3a42;
        --text: #e6e6e6;
        --link: #8ab4f8;
    }
    body { background: var(--bg); color: var(--text); }
    .card, header { background: var(--surface); border-color: var(--border); }
    a { color: var(--link); }
}
```

- `@name` is required. `@namespace` and `@name` together identify the theme. To change a theme you kept, pass its `id` to save_theme, which keeps the old version; saving a new file with the name of a kept one is refused.
- Put every rule inside `@-moz-document` with `url("...")`, `url-prefix("https://example.com/app/")`, a host-pinned `regexp("^https://example\\.com/...")` or `domain("example.com")`, each naming its site (see the ladder above). List several, separated by commas, to cover a few. A theme you make must name its sites: one with no `@-moz-document`, a `regexp()` not pinned to one host, or a condition such as `domain("com")` or `url-prefix("https://")` is refused.
- A theme you make loads nothing from the network: `url()` only with a `data:` address, and no `@import`, `@font-face` or `image-set()`. CSS escapes outside strings are refused too.
- Only http and https pages are touched. Superbird's own pages, local files and Reader View never get themes. Private windows get them only if the person turned that on.

## What to change, and what to leave alone

Restyling someone else's site is not designing a new one. The person likes most of the site as it is, so a good theme is the smallest change that does what they asked.

### Read the ask narrowly

- Do what was asked and nothing beside it. "Dark mode" changes colors only. "Bigger text" changes font size and line height only. "Hide the banner" hides that element only.
- Do not touch layout, fonts, spacing, corner radius, shadows or animation unless the ask is about them. Do not hide things the person did not ask about.
- If the ask is open, such as "make it nicer", say in one line what you plan to change before you write the theme, or offer two versions with `offer_theme_options`.

### Leave images and media alone

- Do not change images, video, canvas, `picture`, SVG illustrations, iframes, embeds, maps, avatars, logos or emoji. Put no `filter`, `invert()`, `hue-rotate()`, `mix-blend-mode`, `opacity` or background on them.
- Never put a `filter` on `html`, `body` or any element that holds images or video, and never make a page dark by inverting it. It turns photos into negatives and breaks parts of the page that were already dark.
- The one exception is an icon that disappears on the new background, such as a black icon on dark gray. Confirm it in a screenshot, then fix only that icon, in this order: `fill: currentColor` or `color` for an inline SVG, a light backing behind a transparent image, and `filter: invert(1)` on that one selector as a last resort. Name the icons you changed when you tell the person what you saved.
- If the person asks for dimmer or adjusted images, do it then, and only as much as they asked.

### Dark mode, step by step

1. Check whether the site has its own dark mode: `prefers-color-scheme` rules, a `[data-theme]` or `.dark` switch on `html` or `body`, or custom properties named for colors. If it does, turn that on (set its switch, or give its variables their dark values) instead of writing your own.
2. If not, define a small palette once on `:root` by role: background, surface, raised surface, border, text, muted text, link and accent. Point the site's own custom properties at it first, then style backgrounds, borders and text by role. Set `color-scheme: dark` so form controls and scrollbars follow.
3. Keep brand colors and code highlighting at their hue; change only their lightness, as much as contrast needs.

### Colors that read well

- Body text needs a contrast of at least 4.5:1 with its background. Large text, input borders, icons that carry meaning and focus rings need at least 3:1.
- Use dark gray, not pure black, and two or three surface steps so cards, menus and dialogs still stand apart from the page.
- Keep hover, focus, visited and selected states visible.
- After `try_theme`, call `computed_style` on a few real elements (body text, a link, a button, a field) and check their colors against these numbers.

### Other rules

- Do not use `!important`; it is not needed.
- Use the CSS variables the page already has when it has them.
- Never try to hide or style password fields to make them look like text.

### Say what you left alone

When you tell the person what you saved, also say what you deliberately did not change, such as "Images and video are unchanged." Then they can ask for more if they want it.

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
3. Learn the site, not only the page. Call `inspect_page` and `computed_style` for real selectors; do not guess class names. When what the script acts on is not on the open page, call `survey_site` with `urls`, `look_for` and `keep_open: true` to find the pages where it shows (see "Explore the site" in make-a-theme).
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
- **Elements that come later.** Most sites build parts of the page after it loads and change pages without loading them. Never stop when an element is missing: watch for it with a `MutationObserver` on `document.documentElement` (`childList: true, subtree: true`) and act on what matches each time, so the script works on every page of the site, whether or not the element is there now. Mark what you handled (a `data-` attribute) so it is not handled twice. If CSS can do it, such as hiding, a theme is better: its rules apply whenever the element shows.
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
Call site_guide with topic "make-a-theme" or "make-a-script" for the full text. The tools: list_customizations and get_customization read what is kept; inspect_page and computed_style show a page's real elements and styles; try_theme and try_script run a draft on the open tab without saving; end_try ends the draft; save_theme and save_script keep the final file; offer_theme_options shows the person versions of a theme to compare on the page and saves the one they pick; set_enabled switches an item on or off; survey_site explores a site's pages, can count where a selector shows and keep the pages open to try a theme on, and check_scope tells where a file would run; browser_theme tells the browser's own colors, to match a site to it. You can never delete one. Passwords, private windows and Superbird's own pages stay out of reach.)SKILL"sv;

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
