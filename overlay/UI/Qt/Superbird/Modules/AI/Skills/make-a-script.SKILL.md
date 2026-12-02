---
name: make-a-script
description: Make a per-site user script for the Superbird browser: JavaScript the person keeps and Superbird runs on matching pages. Use when the person asks to change what a website does (auto-click, expand, rewrite text, add a button, remove an element that CSS cannot).
---

# Make a user script for a site

A user script is a JavaScript file with the standard `==UserScript==` header Tampermonkey and Greasemonkey use. Superbird keeps it and runs it in the page's own JavaScript, at the moment the header asks for, on every normal-window tab whose address matches. A script you save is kept switched off and shows in Themes and Scripts, where the person reads it and switches it on; tell them what you saved and that it waits for them there.

## Steps

1. If CSS alone can do it, use the make-a-theme skill instead: it is safer and cannot run code.
2. Call `list_customizations` with the site's address in `url`. If a script for the site exists, call `get_customization` and update it with `save_script` and its `id`.
3. Learn the page. Call `inspect_page` and `computed_style` for real selectors; do not guess class names.
4. Write the script and call `try_script` with the whole file. It runs on the open tab, then the tab reloads so it runs from the start. It is never saved. Use `read_page`, `page_text` or `screenshot` to check the result and call `try_script` again with fixes. `try_script` refuses a page that has a password field.
5. Call `end_try` (the tab reloads without the script), then `save_script`. It saves without asking but switched off, and a script you replace is switched off again: tell the person what the script does and that it runs once they switch it on in Themes and Scripts (about:customizations).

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
