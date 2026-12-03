---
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
