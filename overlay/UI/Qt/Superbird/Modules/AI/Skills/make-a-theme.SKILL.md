---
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
