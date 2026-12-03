# Superbird

A modular fork of the [Ladybird](https://github.com/LadybirdBrowser/ladybird) browser with pick-and-choose power features you can turn on or off anytime.

Superbird runs safely side-by-side with stock Ladybird using its own app bundle, profile directory, and settings — with upstream auto-updates disabled so it never overwrites itself.

![Superbird with Tree-Style Vertical Tabs, color-coded branches, pinned tabs, and Workspaces](docs/screenshots/hero.png)

## Features

### Tree-Style Vertical Tabs
Keep dozens of tabs manageable in a collapsible tree. Nest child tabs automatically as you browse, tag branches with colors, collapse subtrees with descendant counts, filter tabs inline, and keep pinned tabs in a compact grid at the top.

### Workspaces
Separate your browsing into named, color-coded spaces (like Engineering, Research, Design, or Personal) without opening extra windows. Switch with the sidebar bar, the Command Palette, or `Cmd/Ctrl+1–9` (`Cmd/Ctrl+Shift+1–9` switches tabs). Pinned tabs stay visible across every workspace.

![Workspaces switching between separate tab trees while keeping pinned tabs global](docs/screenshots/workspaces.png)

### Split View
Tile 2 to 4 tabs side by side, stacked, or in a grid inside one window. Split from a tab's context menu, the Command Palette, or by dragging a tab to any edge of the page.

![Three-pane Split View tiling documentation, GitHub, and reference pages](docs/screenshots/split-view.png)

### Command Palette
Press `Cmd/Ctrl+K` (or `F2`) to fuzzy-search open tabs across every workspace and branch, bookmarks, history, and browser commands — or type `=` to evaluate quick math inline.

![Command Palette fuzzy-searching tabs across workspaces and browser actions](docs/screenshots/command-palette.png)

### Reader View
Read articles as clean, script-free text without changing or losing your place on the original page. Trigger it from the address-bar icon or with `Ctrl+Cmd+R` (macOS) / `Ctrl+Alt+R` (Linux), and adjust font, size, line spacing, column width, and theme on the fly.

![Reader View displaying a clean serif article with floating typography controls](docs/screenshots/reader-view.png)

### Glance
`Alt/Opt+Click` any link (or right-click → **Peek in Glance**) to preview it in a floating sheet without cluttering your tab tree. Click **Open as Tab** to keep it, or press `Esc` to dismiss.

![Glance floating sheet previewing a linked Wikipedia article over Hacker News](docs/screenshots/glance.png)

### Swipe Navigation
Swipe sideways on a Mac trackpad to go back or forward, the way **System Settings → Trackpad → More Gestures → Swipe between pages** is set. An arrow slides in from the edge of the page as you swipe and fills in once letting go will navigate. Pages that scroll sideways (carousels, maps, code blocks) keep the gesture until they reach their edge.

### Background Blur
Turn on **Background Blur** in `about:settings#superbird` and the tab strip, toolbar and sidebar turn see-through, with the desktop blurred behind them. A **See-through** slider sets how much shows through. Pages always stay opaque. On macOS it uses the system's own vibrancy, applies to windows you open after turning it on, and steps aside while **Reduce Transparency** is on. On Linux it uses the standard `ext-background-effect-v1` Wayland protocol, so it works on any compositor that supports it, such as Hyprland. On X11, or on a compositor without it, the chrome simply stays solid.

### Themes and Scripts
Keep a theme or a user script for a site and Superbird applies it every time you visit. Themes are UserCSS files (the format Stylus uses) and scripts use the standard `==UserScript==` header. Open `about:customizations` to list, switch on and off, edit, try on the current tab, export, delete, and restore any of the last 20 versions of each. Open a `.user.css` or `.user.js` address and the bar at the top offers a review before anything is installed. Everything works with no AI app connected. Scripts run inside the page with its own access and nothing more: `@require` libraries, `GM_addStyle` and `GM_info` are supported, and anything else a script asks for is refused with a reason. Only web pages are touched, scripts never run in private windows, and themes stay out of them unless you turn that on.

### Inline Autocomplete switch
The address bar fills in the rest of an address you've been to as you type. Don't want that? Turn off **Inline Autocomplete** and the address bar keeps exactly what you type. Return goes there, and the sites you've been to still show in the suggestions list underneath.

### uBO-Compatible Content Blocking
Built on `adblock-rust` with 9 filter lists enabled out of the box (uBO's default lists plus EasyList and EasyPrivacy), auto-refreshing subscriptions, scriptlets, cosmetic filtering, and a live switch between the uBO-compatible blocker and Ladybird's default engine.

![Content blocking settings showing the active uBO-compatible engine and default filter lists](docs/screenshots/content-blocking.png)

### AI connection (off until you turn it on)
Apps such as Claude Desktop can read your tabs and click, type and open tabs through one Model Context Protocol connection. Turn **AI** on in `about:settings` → Superbird, then add `Superbird --mcp` to the app's MCP servers (the **AI connections…** command in the Command Palette shows the exact setting). Each app asks for your approval once, and then reaches the tabs of normal windows. Private windows, Superbird's own pages, local files and password fields stay hidden, and a **Stop** button on the tab takes an app's approval back.

### Themes and scripts made by AI (part of the AI module)
The AI connection has 11 more tools for the themes and scripts above, and two skills (Agent Skills, `make-a-theme` and `make-a-script`) that teach an AI to make them well. An AI can list and read what you keep, look at a page's real elements and styles (`inspect_page`, `computed_style`), try a draft on the open tab without saving it (`try_theme`, `try_script`, `end_try`), and keep the result (`save_theme`, `save_script`) or switch an item on or off (`set_enabled`). It can never delete one. Themes save without asking and show who made them, with the last 20 versions kept. Scripts ask first: Superbird shows the sites and the code and saves only after you allow it, and switching a script on asks too. A script is never tried on a page with a password field, a try ends on its own after about ten minutes or when you press **Stop**, and the tab reloads when a script try ends. The skills reach every app: the connection's instructions name them, the `site_guide` tool returns their text (which Codex reads), and they are MCP prompts (Claude Code lists them as `/mcp__superbird__make-a-theme`).

### AI pane (part of the AI module)
With **AI** on, **Show or hide the AI pane** (Cmd/Ctrl+Alt+I, the brain button, or the Command Palette) opens a pane on the right of each normal window. Its top third lists the themes and scripts for the current tab's site, each with a switch and **Edit**. Its cog swaps the conversation for the whole list: each item gets a trash button (with Undo), **Edit** opens its file in an editor right in the pane with **Try it** and **Save**, and **All themes and scripts** opens `about:customizations` for versions, export and installing from an address. Under it, pick **Claude Code** or **Codex** and talk to it: an orb in the accent color shows whether the agent is reading the page, thinking, using a tool or answering, the pane shows your latest question and its answer, and **N earlier** brings back the ones before. The browser tools an agent uses show only with **Show tool calls** on, and the AI folder is opened or changed from its buttons, both in `about:settings` → Superbird → AI. Each runs through its Agent Client Protocol adapter (needs Node.js; the first start downloads the adapter with `npx`), keeps its own sign-in (Sign in with ChatGPT, an API key, a Claude account; the pane lists the choices the agent offers), and reaches your tabs through the same AI connection above, so the app approval and the hidden-page rules apply to it too. An agent works only in its folder, and every command it wants to run asks first, with Allow or Deny each time.

### Modular by Design
Every feature lives behind its own toggle in `about:settings#superbird`. Turn a module off and it leaves zero UI clutter behind — or strip modules out at compile time with `-DSUPERBIRD_MODULE_<NAME>=OFF`. You can also configure per-module options and custom keyboard shortcuts from the same page.

![Superbird modular settings hub with live toggles for each feature](docs/screenshots/settings-superbird.png)

## Install

On an Apple Silicon Mac, install the latest build with [Homebrew](https://brew.sh):

```sh
brew install --cask caincosta/superbird/superbird
```

Superbird isn't signed with an Apple Developer ID or notarized yet, so the cask clears the quarantine flag on `Superbird.app` after installing it. Without that, macOS refuses to open the app. See the [tap's README](https://github.com/CainCosta/homebrew-superbird) for details. You can also download an archive for macOS or Linux from the [releases page](https://github.com/CainCosta/Superbird/releases).

## Building from Source


```sh
git clone https://github.com/CainCosta/Superbird.git && cd Superbird
make setup        # install dependencies, upstream submodule, Rust toolchain, and patches
make run          # build and launch Superbird
make test         # run fast unit and settings checks
make install      # build and install portable Superbird.app into /Applications (macOS)
```

For architecture notes, patch workflow, module development, and upstream rebasing, see [DEVELOPING.md](DEVELOPING.md).

## What's Next

See [ROADMAP.md](ROADMAP.md) for the full plan and `docs/design/` for design specs.

- Compact / auto-hide toolbar mode
- Persistent web panels and a local Markdown scratchpad
- Auto-archive for inactive tabs
- Named session snapshots and export
- Vim mode and keyboard link hints
- Per-site custom styles (boosts) and command chains

## License

BSD-2-Clause, the same license as the Ladybird fork it builds on. Bundles ship a `LICENSES.txt` covering Ladybird, Superbird, and third-party dependencies. See [LICENSE](LICENSE).
