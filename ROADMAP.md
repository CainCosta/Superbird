# Superbird Roadmap — Tier 0 & Wave 1

Superbird is a **modular, souped-up fork of [Ladybird](https://github.com/LadybirdBrowser/ladybird)** that runs safely side-by-side with regular Ladybird and lets users pick and choose which power features they want turned on.

Everything here is designed around one hard constraint: upstream Ladybird moves fast (~100 commits/day), so **new code lives in `overlay/` and touches upstream only through tiny, stable seams in `patches/`**.

---

## Core Design Rules

1. **Coexist with stock Ladybird:** Installing and running Superbird should never collide with a running stock Ladybird instance or touch its profile, sessions, or settings.
2. **Pick-and-choose modularity:** Every feature is an independent module under `overlay/UI/Qt/Superbird/Modules/<name>/` with:
   - A runtime toggle in `about:settings` -> **Superbird** (zero UI chrome and zero runtime overhead when disabled).
   - Optional CMake feature flags (`-DSUPERBIRD_MODULE_<NAME>=ON/OFF`) for custom stripped builds.
   - Its own sidecar SQLite database (like `TreeTabs.db`) instead of modifying upstream `Sessions.db` or `Bookmarks.db` schemas.
3. **First-party look and feel:** All new Qt chrome uses Ladybird's `Theme::chrome()`, `ChromeStyle::*`, and native `ChromeIcon`s so enabled modules look built-in, not bolted on.
4. **Ship piecemeal:** Each milestone is self-contained, ships with fast C++ unit tests (`./scripts/test-unit.sh`), and must pass both macOS arm64 and Linux x86_64 CI builds before starting the next.

---

## Tier 0 — Foundation: Rename to Superbird, Coexistence & Modular Core

Before stacking more features on top of Tree-Style Tabs, we rebrand to **Superbird**, isolate its identity so it coexists cleanly with stock Ladybird, and lay down one reusable module framework.

> **Status: ✅ Shipped (M0).** Superbird has its own app, profile, IPC, and desktop identity; `Core/` provides `SuperbirdModule`, `ModuleRegistry` + action bus, and the `WindowHost` seam; Tree-Style Tabs is module #1 with its actions on the bus; `about:settings -> Superbird` toggles modules at runtime.

### 0A. Rename & Side-by-Side Coexistence with Stock Ladybird
Right now the fork inherits Ladybird's app identity, profile directory, and single-instance lock, so running both browsers at once collides on the profile lock and shares `Sessions.db` / `Settings.json`.

- **Rebrand to Superbird:** Update `README.md`, `ROADMAP.md`, helper scripts, CI workflow names/artifacts (`Superbird-macOS-arm64`, `Superbird-Linux-x86_64`), and rename the GitHub repository to `Superbird`.
- **Separate profile root:** Point `WebView::Profile` (`upstream/Libraries/LibWebView/Profile.cpp`) and `m_instance_data_directory` (`upstream/Libraries/LibWebView/Application.cpp`) at `Superbird` instead of `Ladybird` (`~/Library/Application Support/Superbird` on macOS, `~/.local/share/Superbird` & `~/.config/Superbird` on Linux).
- **Separate IPC / single-instance identity:** Use `Superbird-` Mach bootstrap port prefix on macOS (`LibWebView/Application.cpp` and `UI/Qt/Application.cpp`) and separate desktop file / bundle identifier (`org.superbird.Superbird`, `Superbird.app` / `Superbird`).
- **Keep upstream internals working:** Ensure `LADYBIRD_SOURCE_DIR`, helper process lookup, and Lagom resource paths continue working seamlessly with zero regressions.
- **Done when:** Stock Ladybird and Superbird can both be open at the same time on macOS and Linux with independent profiles, sessions, and settings.

### 0B. Modular Core & Unified Settings Hub
Replace ad-hoc per-feature wiring with one reusable module framework:

- **Directory layout:**
  ```text
  overlay/UI/Qt/Superbird/
    Core/
      Module.h               # SuperbirdModule interface + lifecycle & action hooks
      ModuleRegistry.{h,cpp} # Registers compiled modules, handles enable/disable
      Action.h               # Shared action descriptor (Command Palette, menus, shortcuts)
      WindowHost.{h,cpp}     # Single per-BrowserWindow attachment point for all modules
    Modules/
      TreeTabs/              # Migrated from overlay/UI/Qt/TreeTabs/
      CommandPalette/
      ReaderView/
      Workspaces/
      SplitView/
      Glance/
  ```
- **Single `BrowserWindow` / `Application` seam:** Instead of adding new pointers and lifecycle calls into `BrowserWindow.cpp` for every future module, `BrowserWindow` owns one `Superbird::WindowHost` that fans out tab/window/settings/style hooks to enabled modules.
- **Unified `about:settings` -> Superbird tab:**
  - Add one `Superbird` category to `about:settings` (`settings.html` + `settings/superbird.js`) showing a clean toggle card for each compiled module (name, short description, on/off switch, and inline sub-settings that expand only when enabled).
  - Persist module enable flags and per-module JSON config cleanly under a single `superbird` settings block so upstream `Settings.h` barely changes when new modules are added.
- **CMake flags:** Expose `-DSUPERBIRD_MODULE_<NAME>=ON` options in `overlay/UI/Qt/Superbird/CMakeLists.txt`.

### 0C. Migrate Tree-Style Tabs to Module #1
- Move existing `overlay/UI/Qt/TreeTabs/` into `overlay/UI/Qt/Superbird/Modules/TreeTabs/` implementing `SuperbirdModule`.
- Register Tree-Style Tabs actions (collapse/expand branch, new child tab, unload branch, close branch, move branch to new window) through `Superbird::Action` so they automatically show up in future modules like the Command Palette.
- Preserve existing `TreeTabs.db` table schema and all existing `TestTreeTabModel` unit tests.

---

## Wave 1 — Pick-and-Choose Power Modules

Each module below is independent, toggleable in `about:settings -> Superbird`, and ordered so earlier modules make later ones even better.

### M1 — Command Palette (`Cmd/Ctrl+K` or `F2`)
*Inspired by Vivaldi Quick Commands, Arc `Cmd+T`, and SigmaOS.*

> **Status: ✅ Shipped (M1).** `Modules/CommandPalette/` fuzzy-ranks open tabs (with Tree Tabs branch context), bookmarks, history, and every bus action (17 browser commands + module actions), evaluates `=` math, and navigates/searches typed input; one 5-line patch lets modules reserve window shortcuts over a focused page (`WindowHost::reserve_shortcut`). Design: `docs/design/M1-command-palette.md`.
- **What it does:** A fast, centered floating Qt modal over the active window with live fuzzy matching across:
  - **Open tabs** (shows workspace/branch context; jump to tab or close it)
  - **Bookmarks & recent history** (via existing `BookmarkStore` and `HistoryStore`)
  - **Browser & Superbird module actions** (auto-discovered from `Superbird::ModuleRegistry` — e.g. *Toggle Reader View*, *Split Current Tab*, *Unload Branch*, *Toggle Force Dark*, *Switch Workspace*, *Open Settings*)
  - **Quick utility evaluators** (simple math expressions like `= 128 * 1.15`, direct URL navigation)
- **Why it comes right after Tier 0:** Almost 100% self-contained in Qt, tiny upstream footprint (one global shortcut hook on `BrowserWindow`), and instantly gives every later Wave 1 module keyboard-first discoverability without cluttering toolbars.
- **Unit tests:** Fuzzy scorer/ranking + math expression parser + action registry filtering.

### M2 — Reader View *(Promoted to Wave 1)*
*Inspired by Firefox Reader View, Safari Reader, and Brave Speedreader.*

> **Status: ✅ Shipped (M2).** `Modules/ReaderView/` adds a pure C++23 HTML tree + `ArticleExtractor` (scoring, allow-list sanitizer, URL resolution, reading time, readerability) and a script-free reader `WebContentView` overlay with font/size/line-height/width/theme controls. Patches: 0007 read-only `view_request_reader_document` Hub snapshot (48 lines), 0008 `LocationEdit::add_page_action` hook (41), 0009 per-view scripting switch that survives page changes (7, needed to guarantee JS stays off). Shortcut is `Ctrl+Cmd+R` on macOS (Cmd+Opt/Shift+R already reload). Design: `docs/design/M2-reader-view.md`.
- **What it does:** Strips navigation clutter, sidebars, and noisy layout from article pages and renders clean, readable typography — **without mutating or losing your place on the original page**.
  - Toggle via a subtle book icon in the address bar (shown when the page looks article-like, or always triggerable via Command Palette / `Cmd/Ctrl+Alt+R`).
  - Clean floating controls for:
    - **Typography:** Serif / Sans / Mono, font size (`-` / `+`), line height, and column width (Narrow / Medium / Wide).
    - **Theme:** Follow System, Light, Sepia, Dark.
    - **Metadata header:** Article title, byline/author, site name, estimated reading time, and original URL link.
  - Toggling Reader View off immediately reveals the untouched live tab underneath with original scroll state intact.
- **Architecture across Ladybird's Hub boundary:**
  - Because Ladybird's Qt UI talks to `WebContent` through the `Hub` process (`RemoteView` -> `HubConnection`), Reader View uses **one clean, read-only extraction seam**:
    1. Request the current document's rendered HTML / article snapshot through a single `Hub` IPC call (`async_view_get_reader_document` -> `did_get_reader_document`).
    2. Run a pure C++23 Readability-style scoring & sanitization extractor in `overlay/UI/Qt/Superbird/Modules/ReaderView/ArticleExtractor.{h,cpp}` (strips scripts/iframes/forms/nav/footer/ads, scores text-density containers, resolves relative image/link URLs against the page's base URL, outputs clean sanitized HTML + metadata).
    3. Display the result in a dedicated sandboxed reader `WebContentView` overlay (with JS disabled and `load_html(...)`) layered over the tab — keeping the original page untouched and preventing any untrusted script execution in Reader mode.
- **Unit tests:** Extensive C++23 `ArticleExtractor` tests (article scoring, noise stripping, script/XSS sanitization, relative URL resolution, reading-time calculation, non-article detection) runnable locally via `./scripts/test-unit.sh` without a full browser build.

### M3 — Workspaces (Spaces)
*Inspired by Arc Spaces, Zen Workspaces, Vivaldi Workspaces, and Sidebery Panels.*

> **Status: ✅ Shipped (M3).** `Modules/Workspaces/` adds a pure `WorkspaceModel` (assignment, visibility, last-active fallback, snapshot↔rows), sidecar `Workspaces.db`, a sidebar switcher (address-field badge with horizontal tabs), "Move to Workspace" tab menu, named palette actions, and `Ctrl+Alt+1–9` (`Ctrl+1–9` on macOS). Works with Tree Tabs (hidden-tab predicate) and stock tabs. Patch 0010 (86 lines, user-approved over the "small" budget because the vertical tab bar lays out by index): hidden tabs take no room/hit area, next/previous tab skip them, a sidebar footer slot, and the profile data directory for sidecar DBs. Pinned tabs are global. Design: `docs/design/M3-workspaces.md`.
- **What it does:** Partition a single window's tabs into named contexts (*Default*, *Work*, *Research*, *Personal*, etc.), each with an icon and optional accent tint.
  - Switching workspaces hides tabs from other workspaces and shows only the active workspace's tabs (pinned tabs can be global or per-workspace).
  - Compact workspace switcher bar at the bottom of the vertical sidebar (or toolbar pill in horizontal tab mode), plus keyboard switching and Command Palette integration.
  - Works smoothly **both** with Tree-Style Tabs enabled (each workspace has its own tree forest) and with stock vertical/horizontal tabs.
- **Persistence:** Sidecar `Workspaces.db` (`Workspaces` table + `SessionTabId -> WorkspaceId` mapping), never modifying `Sessions.db`.
- **Unit tests:** Workspace model CRUD, tab assignment/reassignment, active tab fallback on switch, persistence round-trip.

### M4 — Split View (Tab Tiling)
*Inspired by Zen Split View, Vivaldi Tab Tiling, and Arc Split View.*

> **Status: ✅ Shipped (M4).** `Modules/SplitView/` adds a pure `SplitLayout` tree (2–4 panes, nesting, grid, swap, collapse, normalized ratios) and a nested-`QSplitter` host with per-pane headers and an accent focus border; split from the tab menu, the Command Palette, or by dropping a tab near a page edge. The group steps aside when you visit another tab and returns with its tabs. Patch 0011 (+70/−25, user-approved over the "small" budget): `TabWidget` keeps its own tab list so pages can be lent to a page host (`set_page_host`/`lend_page`/`return_page`), plus `TabBar::on_tab_dropped_outside_strips`. Design: `docs/design/M4-split-view.md`.
- **What it does:** View 2 tabs side-by-side (horizontal or vertical split), extendable to a 3–4 pane grid, inside the same browser window.
  - Trigger from tab context menu (*Split with Current Tab*), dragging a tab to the left/right edge of the viewport, or Command Palette (*Split View: Side by Side*, *Swap Panes*, *Unsplit*).
  - Uses a `QSplitter` container hosting the existing `Tab` / `WebContentView` widgets, with a subtle accent focus border on the active pane and a compact header strip for quick swap/unsplit.
  - Clicking inside any tiled pane makes it the active tab (updating the URL bar and toolbar cleanly).
  - Closing one tiled tab cleanly collapses the split back to normal single-tab view.
- **Upstream seam:** One small content-host seam in `TabWidget` so the central page area can switch between single-tab view and `SplitViewHost` without touching `WebContentView` internals.
- **Unit tests:** Split layout tree model (create split, focus switch, swap, close pane collapse, grid ratios).

### M5 — Glance (Quick Peek)
*Inspired by Zen Glance and Little Arc.*

> **Status: ✅ Shipped (M5).** `Modules/Glance/` adds a pure `GlanceModel` state machine (open/navigate/promote/dismiss, opener tracking, sheet sizing) and a dimmed floating sheet with its own non-tab `WebContentView`, "Open as Tab" (nested under the opener with Tree Tabs), "Copy URL" and Close (Esc/backdrop). Alt/Option+click is consumed inside LibWeb upstream, so Glance intercepts it on the UI side using the hovered link instead. Patch 0012 (+6): `Tab::hovered_link()`, `ActionID::SuperbirdModuleAction`, and a generic `WindowHost::extend_link_context_menu` call for "Peek in Glance". Design: `docs/design/M5-glance.md`.
- **What it does:** Preview any link without opening a full tab or cluttering your tab tree.
  - Trigger via `Alt/Opt + Click` on a link (or right-click -> *Peek in Glance*).
  - Opens a centered, rounded floating modal sheet (~80% viewport) hosting a lightweight `WebContentView` with a minimal top strip: page title/domain, **Open as Tab** (promotes it to a real tab — nested as a child if Tree Tabs is on), **Copy URL**, and **Close (`Esc` or click backdrop)**.
  - Navigating inside Glance stays contained inside the sheet until dismissed or promoted.
- **Upstream seam:** Intercept modified link-open request (or add a context-menu action) in `BrowserWindow`/`Tab` to hand the URL to `GlanceModule` when enabled.
- **Unit tests:** Glance state transitions (open, promote-to-tab handoff, dismiss cleanup, window resize clamping).

### M6 — Tree-Style Tabs Polish *(Already Shipped in v0)*
*Inspired by Sidebery & Tree Style Tab.*

> **Status: ✅ Shipped (M6).** Overlay only, no patches. A quick-filter field tops the tree sidebar (matches by title/URL words, shown under their ancestors with branches opened; Esc clears, Enter opens the first match; "Filter Tabs in Sidebar" on the bus), and branch color tags (tab menu → Branch Color) draw a slim leading bar that a whole subtree inherits. Tags persist through an additive `TreeTabs.db` v2 migration (`color` column). Design: `docs/design/M6-tree-tabs-polish.md`.
- **Already shipped:** Nested tab trees in the vertical sidebar, collapse/expand with count badge, 3-zone drag-and-drop, orphan close policies, multi-select, branch context actions, sidecar SQLite persistence.
- **Wave 1 polish (overlay-only):**
  - Inline quick-filter box at the top of the tree sidebar (filter open tabs by title/URL without leaving the sidebar).
  - Subtle branch color tags (dot/bar accent) persisted in `TreeTabs.db`.

### M7 — uBO-compatible Content Blocking
*Full uBO filter list, scriptlet, redirect, CSP, and procedural cosmetic parity built on `adblock-rust` with strict GPLv3 isolation.*

> **Status: ✅ Shipped (M0–M6).** Enables uBO's 7 default filter lists plus EasyList and EasyPrivacy by default (with per-list `! Expires:` / `! Diff-Expires:` refresh), `!#if` preprocessing, byte-framed trust-isolated bundles (`trusted-*` scriptlets gated to trusted lists, custom filters untrusted by default), document-start scriptlet injection across main docs/iframes/`srcdoc`/`about:blank`, `$redirect`, `$removeparam`, `$csp`, WebSocket blocking, procedural & action cosmetic filtering (`:has-text`, `:upward`, `:matches-css`, `:matches-attr`, `:matches-path`, `:min-text-length`, `:xpath`, `:remove()`, `:remove-attr()`, `:remove-class()`, `:style()`), per-site **Cosmetic filtering** toggle in `SiteSettingsPopover`, live **uBO-compatible** vs **Default Ladybird** mode switch in `about:settings -> Superbird`, `SBCE0001` binary snapshot cache (110.9 ms cold → 11.6 ms warm; 4.95 µs/req), opt-in filtering logger, and runtime `ubo-resources.json` converter (`scripts/build-ubo-resources.mjs`, zero GPLv3 assets vendored). Patches `0022`–`0028` (`+712/−63` across upstream seams; 3,703 lines in `overlay/`, `scripts/`, `tests/`). Design, benchmarks & known gaps: `docs/design/proposal-ublock-origin.md`.

### M8 — Multi-Provider Password Manager
*Native BSD-2 Bitwarden/Vaultwarden client, built-in encrypted Local Vault, and 1Password (`op` CLI v2) bridge behind one provider-agnostic autofill engine & Qt UI.*

> **Status: ✅ Shipped (M0–M4).** `Modules/Passwords/` (guarded by `SUPERBIRD_MODULE_PASSWORDS`) provides a Qt-free C++23 crypto/matching/TOTP/generator/CSV core, native C++ `LibWeb` autofill engine (`PasswordAutofill` with strict frame-origin verification, OOPIF focus guard, and trusted `input`/`change` events for React/Vue/Next.js SPAs), address-bar key icon + `PasswordPopover`, anchored `InlineAutofillPopover`, editable-field context menu, `Cmd/Ctrl+Shift+L`, Command Palette actions, Save/Update `NotificationBar` (with "Never for this site" and private-browsing suppression), 30s clipboard auto-clear, sidecar encrypted `Passwords.db` (zero plaintext on disk), OS biometric keyring helpers (macOS `Security`+`LocalAuthentication`, Linux D-Bus `org.freedesktop.secrets`), and three pluggable providers: Native Bitwarden/Vaultwarden (async `CURL::libcurl` + OpenSSL 3.6.5, US/EU/Custom, PBKDF2/Argon2id, 2FA/`newDeviceOtp`/API key/refresh, RSA-OAEP org vaults, offline cache, create/update), Built-in Local Vault (Argon2id + AES-256-GCM + Apple/Chrome/Bitwarden/1Password CSV import/export), and 1Password `op` CLI v2 bridge. Patches `0030`–`0031` (`+221/−0`; ~13,470 lines in `overlay/` and `tests/`). Design & verification: `docs/design/proposal-passwords.md`.

---

## Execution Order

| Milestone | Scope | Upstream Patch Footprint | Key Verification |
| :--- | :--- | :--- | :--- |
| **M0** ✅ | Tier 0: Rename to Superbird + coexistence (`Superbird` profile/bundle/lock) + `SuperbirdModule` registry + `about:settings -> Superbird` + migrate Tree Tabs | Small (Profile, App identity, 1 `WindowHost` seam, 1 Settings tab) | Both browsers run side-by-side; Tree Tabs toggleable on/off cleanly; green macOS + Linux CI |
| **M1** ✅ | Command Palette (`Cmd/Ctrl+K` / `F2`) + action bus | Tiny (1 shortcut hook) | Fuzzy/math unit tests + opens & executes actions on macOS + Linux |
| **M2** ✅ | Reader View (Hub IPC extraction + C++23 `ArticleExtractor` + reader overlay & typography controls) | Small (1 read-only Hub/RemoteView IPC message + address bar icon hook) | `ArticleExtractor` sanitization & scoring unit tests + green macOS + Linux CI |
| **M3** ✅ | Workspaces (Spaces) + `Workspaces.db` + sidebar/toolbar switcher | Small (`TabWidget` / `TreeTabView` filter seam) | Workspace model unit tests + works with both Tree Tabs and regular tabs |
| **M4** ✅ | Split View (2-pane / grid tab tiling) | Small (`TabWidget` page host seam) | Split layout unit tests + focus/close/resize stability |
| **M5** ✅ | Glance (Quick Peek floating sheet + promote to tab) | Tiny (link modifier / context menu hook) | Glance lifecycle tests + promotes cleanly into Tree Tabs |
| **M6** ✅ | Tree-Style Tabs Wave 1 polish (sidebar filter box + branch color tags) | None (overlay-only!) | TreeTabModel unit tests |
| **M7** ✅ | uBO-compatible Content Blocking (lists, `!#if`, scriptlets, `$redirect`/`$removeparam`/`$csp`/WebSocket, procedural cosmetics, per-site cosmetic switch, mode switch, snapshot cache, opt-in logger) | 7 seams (`0022`–`0028`, `+712/−63`) | Rust/C++/Node unit tests, LibWeb `test-web` (16/16), WebDriver tests, live YouTube & Chromium+uBO 1.77.2 comparison |
| **M8** ✅ | Multi-Provider Password Manager (Native Bitwarden/Vaultwarden, Built-in Local Vault, 1Password `op` v2, OS biometric keyring, LibWeb origin-checked autofill, Qt popover/inline/save-bar UI) | 2 seams (`0030`–`0031`, `+221/−0`) | `TestPasswords` + mock Bitwarden HTTP E2E, `test-web` (`superbird-*` 5/5), `TestUIQt`, WebDriver E2E, live `Passwords.db` zero-plaintext audit, portable macOS bundle |
| **M9** ✅ | AI connection (one MCP connection apps such as Claude Desktop use to read pages, manage tabs, click and type; off by default, one approval per app, private windows and password fields hidden) | 2 seams (`0059`–`0060`: Hub text-action IPC, `--mcp` entry) | `TestAi` (policy, approvals, tool schemas, MCP session, page outline, wire) + scripted MCP client against a live build |
| **M10** ✅ | AI pane (right-side pane running Claude Code and Codex through their Agent Client Protocol adapters; a chosen folder per agent, each command asking first, sign-in left to the agents) | none (overlay only) | `TestAcpClient` (protocol, sign-in, permission asks, folders) |

---

## Deferred to Wave 2+ (Out of Scope for Now)

Keeping Wave 1 tight means holding these until the modular platform and Wave 1 modules are rock-solid:
- Compact / Auto-Hide Chrome mode — **in progress:** `Modules/CompactChrome/` + patch 0033 (`TabWidget::set_toolbar_overlay_host`). Design: `docs/design/W2-compact-chrome.md`.
- Persistent Web Panels & local Markdown Scratchpad
- Auto-Archive / Tab Lifecycle rules
- Named Session Snapshots & Export
- Vim Mode & Link Hints (`f`/`F` overlays)
- Per-site Boosts (user CSS / element zapper) & Command Chains

---

## Future Features (Parked)

Ideas we've looked at and chosen to hold for later, with what each one needs before it can start.

| Item | Why it's parked | What it needs |
| :--- | :--- | :--- |
| **AI file upload (`upload_file` MCP tool)** | When an agent clicks an `<input type=file>`, the page runs the click but never asks the browser for a file, so there is no picker request for the AI connection to answer. The WebContent → UI file-picker message already exists; an AI click just never reaches it. Medium difficulty. | Make an AI click on a file field open the picker the way a person's click does, then let the AI connection answer that picker with a file from the AI folder instead of showing the dialog. |
| **Apple Passwords provider** | Benched 2026-11-30. Apple only lets signed, allowlisted browsers talk to its password helper. | A $99 Apple Developer ID, signing, and a PR to Apple's browser allowlist. Stopgap idea: drive a hidden Chromium-based browser the way `bendews/apw` does. |
| **Hard tier of AI developer tools** | Each needs deep engine work, unlike the easy and medium tiers shipped in PRs #91 and #93. | Isolated AI profiles, network mocking/throttling/offline, WebSocket and SSE frame inspection, source maps (also fixes breakpoint line mapping), cache and service worker tools, memory profiling, traces/video/visual regression. |
| **Styling alpha** | Planned as the next alpha after the current one. | Mostly visual upgrades across the app, including the AI pane, using `Theme` roles only. |
