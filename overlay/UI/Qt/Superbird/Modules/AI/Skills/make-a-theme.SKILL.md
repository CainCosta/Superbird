---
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
