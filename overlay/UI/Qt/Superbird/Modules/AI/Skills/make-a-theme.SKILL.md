---
name: make-a-theme
description: Make a per-site theme for the Superbird browser: restyle a website with CSS the person keeps and Superbird applies every visit. Use when the person asks to change how a site looks (dark mode, bigger text, hide a banner, different colors or fonts).
---

# Make a theme for a site

A theme is a UserCSS file: CSS with a small header, the same format the Stylus extension uses. Superbird keeps it, applies it to every normal-window tab whose address matches, and puts it after the page's own styles, so it wins ties without `!important`.

## Steps

1. Call `list_customizations` with the site's address in `url`. If a theme for the site exists, call `get_customization` and change it with `save_theme` and its `id` instead of making a second one.
2. Look at the page. Call `inspect_page` (give a `selector` to look inside one part) to learn real tags, ids and classes. Call `computed_style` on an element to see the colors, fonts and sizes it has now. Never guess class names; pages change them often, so prefer stable ones (ids, semantic tags, `[data-*]`, `[aria-*]`).
3. Write the theme and call `try_theme` with the whole file. It applies to the open tab at once and is never saved. Use `screenshot` to look at the result, change the file and call `try_theme` again until it is right.
4. Call `end_try`, then `save_theme` with the final file. Themes save without asking. Tell the person what you saved and that they can switch it off or restore an earlier version in Themes and Scripts (about:customizations).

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
- Put every rule inside `@-moz-document` with `domain("example.com")`, `url-prefix("https://example.com/app/")` or `url("...")`, each naming its site. List several, separated by commas, to cover a few sites. A theme you make must name its sites: one with no `@-moz-document`, with `regexp()`, or with a condition such as `domain("com")` or `url-prefix("https://")` is refused.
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
