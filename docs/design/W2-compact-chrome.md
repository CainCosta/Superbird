# Wave 2 — Compact Chrome (auto-hide toolbar): design note

## What it does
With the module on (it's off by default; about:settings → Superbird), the toolbar stops taking a row above the page. It
slides down over the top of the page when the pointer reaches the page's top edge (or anything above it, such as the
tab strip), and slides away 400 ms after the pointer leaves it. It also comes down while keyboard focus is in it
(Cmd/Ctrl+L, a new tab) and goes as soon as focus moves back to the page. A menu or popover opened from the toolbar
keeps it down until it closes. **Compact Chrome: Toggle Toolbar** (`Ctrl/Cmd+Alt+C`, in the Command Palette and
changeable in settings) gives the current window its toolbar row back, and takes it away again; this isn't saved.

The option **Show the toolbar at the top edge** turns the pointer reveal off, leaving only focus.

With **everything in the sidebar**, the toolbar already lives in the open sidebar, so the module leaves it there. In
full screen the toolbar is hidden as usual.

## Files
`overlay/UI/Qt/Superbird/Modules/CompactChrome/`

| File | Qt? | Purpose |
|---|---|---|
| `CompactChromeModel.{h,cpp}` | no | `RevealModel`: shown/hidden from the toolbar's row, pointer position (reveal zone = top 8 px of the page and above; keep zone = toolbar + 16 px), button-down drags, focus, pending conceal, and open popups delaying it. |
| `CompactChromeActions.{h,cpp}` | no | The `compact_chrome.toggle` bus action. |
| `CompactChromeModule.{h,cpp}` | yes | A host widget (native on macOS and the RHI path, like the bookmarks bar on hover) that holds the toolbar, clipped as it slides; a qApp event filter for the pointer (window-level events, as `WindowControlsReveal` does, since the page view is native); focus tracking; the slide animation (`Motion::FAST`/`EXIT`, reduced motion respected); and the page overlay height on surface-backed views (Linux Vulkan, Windows D3D). |

## Seam
**Patch 0033 (+68/−2), `TabWidget::set_toolbar_overlay_host(host, place_host)`.** Wherever the toolbar would follow the
page column (horizontal tabs, open sidebar) or run across the window (collapsed sidebar), it moves into the module's
host instead of taking room in the layout, and TabWidget reports the rect its row would take each time it may change
(the same moments `place_toolbar_over_page_column()` already runs), or an empty rect when the toolbar is in the sidebar
or the tab bar is hidden. Passing nothing rebuilds the layout with the toolbar back in its row. Above a collapsed sidebar on macOS,
TabWidget also gives the bookmarks bar's container leading room for the traffic lights, which `BookmarksBarContainer`
places the bar after.

## Known gaps
- Tried on macOS (sidebar open and collapsed); still needs a pass on Linux.
- With the sidebar collapsed on macOS, the native traffic lights stay at the window's top-left over the page while the
  toolbar is up. The bookmarks bar (Always) then heads the window, so it starts after them instead of under them.
- The bookmarks bar (Always) and notification bars head the page column, so the revealed toolbar covers them; with the
  bookmarks bar on hover, both reveal at the page top.

## Test plan
`tests/TestCompactChrome.cpp`: reveal zone edges (below, beside, above), drags don't reveal, keep zone and conceal
delay, leaving the window, open popup delays conceal, focus holds and releases (with the pointer near, and to a popup),
hover reveal off, empty row (full screen / sidebar) clears holds, and the toggle action only while enabled.
