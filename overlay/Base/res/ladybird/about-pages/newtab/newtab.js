/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// Superbird's New Tab page. The New Tab module answers it through the WebUI bridge (`ladybird.sendMessage` out,
// "WebUIMessage" events in). Without the module there is no bridge, and the page stays blank.

// Short keywords for the built-in engines. Any engine can also be named by the start of its name ("@duck").
const ENGINE_KEYWORDS = {
    Bing: "b",
    Brave: "br",
    DuckDuckGo: "d",
    Ecosia: "e",
    Google: "g",
    Kagi: "k",
    Mojeek: "m",
    Startpage: "s",
    Yahoo: "y",
};

const ENGINE_COLORS = {
    Bing: "#1a73b5",
    Brave: "#e2502e",
    DuckDuckGo: "#de5833",
    Ecosia: "#2f9e5f",
    Google: "#4285f4",
    Kagi: "#e8a317",
    Mojeek: "#6b8e23",
    Startpage: "#5865c7",
    Yahoo: "#6001d2",
};

const FALLBACK_COLORS = ["#4a77d4", "#2a9d6e", "#d24b3e", "#e07b24", "#6b4fc8", "#3d8fb0", "#c03a7a", "#5f6b7a"];
const SUGGEST_DELAY_MS = 120;
const TILE_SHORTCUT_COUNT = 8;

const state = {
    loaded: false,
    page: null,
    // The engine this one search goes to, when it isn't the default.
    oneOffEngine: null,
    popup: null, // "engines" | "suggestions" | null
    suggestions: { local: [], remote: [] },
    selectedIndex: -1,
    requestId: 0,
    suggestTimer: 0,
    openMenu: null,
};

function send(name, data = {}) {
    if (typeof ladybird !== "undefined") ladybird.sendMessage(name, data);
}

function element(tag, properties = {}, children = []) {
    const node = document.createElement(tag);
    for (const [key, value] of Object.entries(properties)) {
        if (value === undefined || value === null || value === false) continue;
        if (key === "className") node.className = value;
        else if (key === "text") node.textContent = value;
        else if (key === "dataset") Object.assign(node.dataset, value);
        else if (key.startsWith("on")) node.addEventListener(key.slice(2).toLowerCase(), value);
        else node.setAttribute(key, value === true ? "" : value);
    }
    for (const child of [].concat(children)) {
        if (child === null || child === undefined || child === false) continue;
        node.append(child instanceof Node ? child : document.createTextNode(String(child)));
    }
    return node;
}

const SVG_ATTRIBUTES = {
    width: "18",
    height: "18",
    viewBox: "0 0 24 24",
    fill: "none",
    stroke: "currentColor",
    "stroke-width": "2",
    "stroke-linecap": "round",
    "stroke-linejoin": "round",
    "aria-hidden": "true",
};

function svg(path) {
    const node = document.createElementNS("http://www.w3.org/2000/svg", "svg");
    for (const [name, value] of Object.entries(SVG_ATTRIBUTES)) node.setAttribute(name, value);
    const shape = document.createElementNS("http://www.w3.org/2000/svg", "path");
    shape.setAttribute("d", path);
    node.append(shape);
    return node;
}

const ICONS = {
    bookmarks: "M6 3h12v18l-6-4-6 4z",
    history: "M12 3a9 9 0 1 0 0 18a9 9 0 1 0 0-18zM12 7v5l3 2",
    downloads: "M12 4v11M7 11l5 5 5-5M5 20h14",
    passwords: "M8 11a4 4 0 1 0 0 8a4 4 0 1 0 0-8zM11 13l8-8M16 8l2 2",
    search: "M11 4a7 7 0 1 0 0 14a7 7 0 1 0 0-14zM20 20l-4-4",
    page: "M6 3h9l4 4v14H6zM14 3v5h5",
};

// A page's favicon, or what stands in for it.
function favicon(base64Png, makeFallback) {
    return base64Png ? element("img", { src: `data:image/png;base64,${base64Png}`, alt: "" }) : makeFallback();
}

// Cmd or Ctrl opens a link in a new tab.
function wantsNewTab(event) {
    return event.metaKey || event.ctrlKey;
}

function colorFor(text) {
    let hash = 0;
    for (const character of text) hash = (hash * 31 + character.codePointAt(0)) >>> 0;
    return FALLBACK_COLORS[hash % FALLBACK_COLORS.length];
}

function firstLetter(text) {
    const letter = [...(text || "?").replace(/^www\./, "")][0] || "?";
    return letter.toUpperCase();
}

// Engines.

function engines() {
    return state.page?.engines ?? [];
}

function defaultEngine() {
    const list = engines();
    return (
        list.find(engine => engine.name === state.page?.defaultEngine) ??
        list.find(engine => engine.name === "DuckDuckGo") ??
        list[0] ??
        null
    );
}

function currentEngine() {
    return state.oneOffEngine ?? defaultEngine();
}

function compactName(engine) {
    return engine.name.toLowerCase().replace(/[^\p{L}\p{N}]+/gu, "");
}

function shortestFreeKeyword(engine, taken) {
    const name = compactName(engine) || engine.name.toLowerCase();
    for (let length = 1; length <= name.length; ++length) {
        const candidate = name.slice(0, length);
        if (!taken.has(candidate)) return candidate;
    }
    return name;
}

// The keywords of the engine list, worked out once per list: list order decides who gets a shorter one.
let keywordCache = { engines: null, byName: new Map(), taken: new Set() };

// A built-in engine has its own keyword. Any other gets the shortest start of its name that no engine before it has.
function keywordFor(engine) {
    if (Object.hasOwn(ENGINE_KEYWORDS, engine.name)) return ENGINE_KEYWORDS[engine.name];
    const list = engines();
    if (keywordCache.engines !== list) {
        const byName = new Map();
        const taken = new Set(Object.values(ENGINE_KEYWORDS));
        for (const other of list) {
            // NB: An engine that shares a name with one before it gets that one's keyword.
            if (Object.hasOwn(ENGINE_KEYWORDS, other.name) || byName.has(other.name)) continue;
            const keyword = shortestFreeKeyword(other, taken);
            byName.set(other.name, keyword);
            taken.add(keyword);
        }
        keywordCache = { engines: list, byName, taken };
    }
    return keywordCache.byName.get(engine.name) ?? shortestFreeKeyword(engine, keywordCache.taken);
}

function engineForKeyword(word) {
    const typed = word.toLowerCase();
    if (!typed) return null;
    const list = engines();
    return (
        list.find(engine => keywordFor(engine) === typed) ??
        list.find(engine => compactName(engine).startsWith(typed)) ??
        null
    );
}

function engineMark(engine) {
    return element("span", {
        className: "engine-mark",
        style: `background-color: ${(Object.hasOwn(ENGINE_COLORS, engine.name) ? ENGINE_COLORS[engine.name] : colorFor(engine.name))}`,
        text: firstLetter(engine.name),
        "aria-hidden": "true",
    });
}

function searchUrl(engine, query) {
    return engine.queryUrl.split("%s").join(encodeURIComponent(query));
}

// Text that is an address rather than a search: it has a scheme, or looks like a host name.
function addressFor(text) {
    const trimmed = text.trim();
    if (!trimmed || /\s/.test(trimmed)) return null;
    if (/^(https?|file|about):/i.test(trimmed)) return trimmed;
    // NB: What follows the host and port can start with a path, a query or a fragment: example.com?q=1, localhost#top.
    if (/^localhost(:\d+)?([/?#].*)?$/i.test(trimmed)) return `http://${trimmed}`;
    // An IPv4 address opens as in the address bar: over http on a local network (a router's, say), else https.
    // NB: Only plain dotted decimal: 010.0.0.1 is octal to the URL parser, and 999.1.1.1 is no address.
    const octet = "(25[0-5]|2[0-4]\\d|1\\d\\d|[1-9]?\\d)";
    const ipv4 = new RegExp(`^${octet}\\.${octet}\\.${octet}\\.${octet}(:\\d+)?([/?#].*)?$`).exec(trimmed);
    if (ipv4) {
        const [a, b] = [Number(ipv4[1]), Number(ipv4[2])];
        const local = a === 0 || a === 10 || a === 127 || (a === 172 && b >= 16 && b <= 31) || (a === 192 && b === 168) || (a === 169 && b === 254);
        return `${local ? "http" : "https"}://${trimmed}`;
    }
    const host = /^([\w-]+(?:\.[\w-]+)+)(:\d+)?([/?#].*)?$/.exec(trimmed);
    if (host && /\.[a-z]{2,}$/i.test(host[1])) return `https://${trimmed}`;
    return null;
}

// The address the text opens on Enter: only while searching the default engine, since picking another engine for
// this search says the text is meant as a search.
function typedAddress(text, engine = currentEngine()) {
    return engine === currentEngine() && !state.oneOffEngine ? addressFor(text) : null;
}

function setOneOffEngine(engine) {
    const fallback = defaultEngine();
    state.oneOffEngine = engine && fallback && engine.name === fallback.name ? null : engine;
    renderEngineChip();
    // NB: Another engine changes the rows (a typed address opens only on the default one), so none stays picked.
    state.selectedIndex = -1;
    if (state.popup === "suggestions") renderPopup();
}

function cycleEngine(step) {
    const list = engines();
    if (list.length < 2) return;
    const current = currentEngine();
    const index = Math.max(
        0,
        list.findIndex(engine => engine.name === current?.name)
    );
    setOneOffEngine(list[(index + step + list.length) % list.length]);
    requestSuggestions();
}

// Search.

const input = () => document.getElementById("search-input");

function go(url, inNewTab) {
    if (inNewTab) {
        send("openInNewTab", { url });
        return;
    }
    window.location.href = url;
}

function submitSearch({ text = input().value, engine = currentEngine(), inNewTab = false, forceSearch = false, address = null } = {}) {
    const query = text.trim();
    if (!query) return;
    address ??= !forceSearch ? typedAddress(query, engine) : null;
    if (address) {
        // NB: The browser opens only web, about: and file: addresses in a new tab for the page.
        if (inNewTab && !/^(https?|about|file):/i.test(address)) inNewTab = false;
        go(address, inNewTab);
    } else if (engine) {
        go(searchUrl(engine, query), inNewTab);
    }
    if (inNewTab) {
        input().value = "";
        setOneOffEngine(null);
        closePopup();
    }
}

// Typing "@k " picks an engine for this search.
function takeKeyword() {
    const field = input();
    const match = /^@(\S+)\s/.exec(field.value);
    if (!match) return;
    const engine = engineForKeyword(match[1]);
    if (!engine) return;
    field.value = field.value.slice(match[0].length);
    setOneOffEngine(engine);
}

function requestSuggestions() {
    clearTimeout(state.suggestTimer);
    const query = input().value;
    if (!query.trim() || query.startsWith("@")) {
        state.suggestions = { local: [], remote: [] };
        state.selectedIndex = -1;
        if (query.startsWith("@")) openPopup("suggestions");
        else closePopup();
        return;
    }
    state.suggestTimer = setTimeout(() => {
        state.requestId += 1;
        send("suggest", { requestId: state.requestId, engine: currentEngine()?.name ?? "", query });
    }, SUGGEST_DELAY_MS);
}

function suggestionRows() {
    const rows = [];
    const query = input().value.trim();
    const engine = currentEngine();
    // NB: Enter opens a typed address, so the row for it comes first, and searching for the text comes second.
    const address = query ? typedAddress(query) : null;
    if (address) rows.push({ kind: "address", text: query, url: address });
    if (query && engine) {
        rows.push({ kind: "search", text: query, engine });
        for (const text of state.suggestions.remote) {
            if (text.toLowerCase() !== query.toLowerCase()) rows.push({ kind: "search", text, engine });
        }
    }
    for (const entry of state.suggestions.local) rows.push({ kind: "page", entry });
    return rows;
}

function activateRow(row, inNewTab) {
    if (row.kind === "address") submitSearch({ text: row.text, inNewTab, address: row.url });
    else if (row.kind === "search") submitSearch({ text: row.text, engine: row.engine, inNewTab, forceSearch: true });
    else go(row.entry.url, inNewTab);
}

// The popup under the field.

function openPopup(kind) {
    state.popup = kind;
    renderPopup();
}

function closePopup() {
    state.popup = null;
    state.selectedIndex = -1;
    renderPopup();
}

function renderEngineChip() {
    const chip = document.getElementById("engine-chip");
    if (!chip) return;
    const engine = currentEngine();
    chip.replaceChildren();
    if (!engine) {
        chip.append("Search");
        return;
    }
    chip.append(engineMark(engine), engine.name, element("span", { className: "caret", text: "▾", "aria-hidden": "true" }));
    chip.classList.toggle("one-off", Boolean(state.oneOffEngine));
    chip.setAttribute(
        "aria-label",
        state.oneOffEngine ? `Searching ${engine.name} for this search only. Choose an engine` : `Searching ${engine.name}. Choose an engine`
    );
    input().placeholder = state.oneOffEngine ? `Search ${engine.name} just this once` : `Search ${engine.name} or type an address`;
}

function oneOffEngineRow() {
    const query = input().value.trim();
    const current = currentEngine();
    const fallback = defaultEngine();
    return element("div", { className: "one-off-engines" }, [
        element("span", { className: "label", text: "This search only:" }),
        ...engines().map(engine =>
            element(
                "button",
                {
                    type: "button",
                    className: `pill${engine.name === current?.name ? " current" : ""}`,
                    title: engine.name === fallback?.name ? `${engine.name} (your default)` : `Search ${engine.name} just this once`,
                    onClick: event => {
                        event.preventDefault();
                        if (query) {
                            submitSearch({ engine, inNewTab: wantsNewTab(event) });
                        } else {
                            setOneOffEngine(engine);
                            input().focus();
                        }
                    },
                },
                [
                    engineMark(engine),
                    engine.name,
                    element("span", {
                        className: "keyword",
                        text: engine.name === fallback?.name ? "default" : `@${keywordFor(engine)}`,
                    }),
                ]
            )
        ),
    ]);
}

function renderPopup() {
    const popup = document.getElementById("search-popup");
    if (!popup) return;
    popup.replaceChildren();
    input().setAttribute("aria-expanded", state.popup === "suggestions" ? "true" : "false");
    document.getElementById("engine-chip").setAttribute("aria-expanded", state.popup === "engines" ? "true" : "false");

    if (state.popup === "engines") {
        popup.hidden = false;
        popup.setAttribute("role", "listbox");
        popup.append(element("div", { className: "popup-label", text: "Search with" }));
        const current = currentEngine();
        const fallback = defaultEngine();
        for (const engine of engines()) {
            popup.append(
                element(
                    "button",
                    {
                        type: "button",
                        role: "option",
                        className: `row${engine.name === current?.name ? " selected" : ""}`,
                        "aria-selected": engine.name === current?.name ? "true" : "false",
                        onClick: () => {
                            setOneOffEngine(engine);
                            closePopup();
                            input().focus();
                            requestSuggestions();
                        },
                    },
                    [
                        engineMark(engine),
                        element("span", { className: "row-text", text: engine.name }),
                        element("span", {
                            className: "row-note",
                            text: engine.name === fallback?.name ? "Default" : `@${keywordFor(engine)}`,
                        }),
                    ]
                )
            );
        }
        popup.append(
            element("div", { className: "popup-label", style: "text-transform: none; letter-spacing: 0; font-weight: 400" }, [
                "Picking one here changes only the next search. ",
                element("a", { href: "about:settings#search", text: "Change your default" }),
            ])
        );
        return;
    }

    if (state.popup !== "suggestions") {
        popup.hidden = true;
        return;
    }

    const rows = suggestionRows();
    const query = input().value;
    if (rows.length === 0 && !query.startsWith("@")) {
        popup.hidden = true;
        return;
    }
    popup.hidden = false;
    popup.setAttribute("role", "listbox");

    const engine = currentEngine();
    let index = 0;
    // NB: The rows come in this order, so the index of each matches the index into suggestionRows().
    const option = (row, children) => {
        const rowIndex = index++;
        return element(
            "button",
            {
                type: "button",
                role: "option",
                id: `suggestion-${rowIndex}`,
                className: `row${rowIndex === state.selectedIndex ? " selected" : ""}`,
                "aria-selected": rowIndex === state.selectedIndex ? "true" : "false",
                onClick: event => activateRow(row, wantsNewTab(event)),
            },
            children
        );
    };
    const addressRows = rows.filter(row => row.kind === "address");
    const searchRows = rows.filter(row => row.kind === "search");
    const pageRows = rows.filter(row => row.kind === "page");
    for (const row of addressRows) {
        popup.append(
            option(row, [
                element("span", { className: "row-icon" }, svg(ICONS.page)),
                element("span", { className: "row-text", text: row.text }),
                element("span", { className: "row-note", text: "Open site" }),
            ])
        );
    }
    if (searchRows.length > 0) {
        popup.append(element("div", { className: "popup-label", text: state.page.suggestions ? `${engine?.name ?? "Search"} suggestions` : `Search with ${engine?.name ?? "the web"}` }));
        for (const row of searchRows)
            popup.append(option(row, [element("span", { className: "row-icon" }, svg(ICONS.search)), element("span", { className: "row-text", text: row.text })]));
    }
    if (pageRows.length > 0) {
        popup.append(element("div", { className: "popup-label", text: "From your history" }));
        for (const row of pageRows) {
            popup.append(
                option(row, [
                    element("span", { className: "row-icon" }, favicon(row.entry.faviconBase64Png, () => svg(ICONS.page))),
                    element("span", { className: "row-text", text: row.entry.title || row.entry.url }),
                    element("span", { className: "row-note", text: row.entry.bookmarked ? "Bookmark" : "" }),
                ])
            );
        }
    }
    if (engines().length > 1) popup.append(oneOffEngineRow());

    if (state.selectedIndex >= 0) input().setAttribute("aria-activedescendant", `suggestion-${state.selectedIndex}`);
    else input().removeAttribute("aria-activedescendant");
}

function onSearchKeyDown(event) {
    const rows = state.popup === "suggestions" ? suggestionRows() : [];
    const inNewTab = wantsNewTab(event);
    switch (event.key) {
        case "Enter":
            event.preventDefault();
            if (state.selectedIndex >= 0 && rows[state.selectedIndex]) activateRow(rows[state.selectedIndex], inNewTab);
            else submitSearch({ inNewTab });
            break;
        case "Tab":
            // NB: Tab switches engines only for text being typed, so that from an empty field it moves on to the tiles.
            if (engines().length < 2 || event.altKey || inNewTab || !input().value.trim()) return;
            event.preventDefault();
            cycleEngine(event.shiftKey ? -1 : 1);
            break;
        case "ArrowDown":
        case "ArrowUp":
            if (rows.length === 0) return;
            event.preventDefault();
            // NB: -1 is the field itself, between the last row and the first.
            if (event.key === "ArrowDown") state.selectedIndex = state.selectedIndex + 1 >= rows.length ? -1 : state.selectedIndex + 1;
            else state.selectedIndex = state.selectedIndex - 1 < -1 ? rows.length - 1 : state.selectedIndex - 1;
            renderPopup();
            break;
        case "Escape":
            if (state.popup) closePopup();
            else if (state.oneOffEngine) setOneOffEngine(null);
            else input().value = "";
            break;
        case "Backspace":
            // Backspace in an empty field goes back to the default engine.
            if (!input().value && state.oneOffEngine) {
                event.preventDefault();
                setOneOffEngine(null);
            }
            break;
    }
}

// Frequently visited sites.

function closeMenu() {
    if (!state.openMenu) return;
    state.openMenu.menu.remove();
    state.openMenu.button.setAttribute("aria-expanded", "false");
    state.openMenu = null;
}

function openTileMenu(tile, button, index) {
    closeMenu();
    const pinned = state.page.tiles.filter(each => each.pinned);
    const pinnedIndex = pinned.findIndex(each => each.url === tile.url);
    const item = (label, action) =>
        element(
            "button",
            {
                type: "button",
                role: "menuitem",
                className: "row",
                onClick: event => {
                    event.preventDefault();
                    event.stopPropagation();
                    closeMenu();
                    action();
                },
            },
            [element("span", { className: "row-text", text: label })]
        );
    const items = [item("Open in new tab", () => go(tile.url, true))];
    if (tile.pinned) {
        if (pinnedIndex > 0) items.push(item("Move left", () => send("movePinnedSite", { url: tile.url, index: pinnedIndex - 1 })));
        if (pinnedIndex >= 0 && pinnedIndex < pinned.length - 1)
            items.push(item("Move right", () => send("movePinnedSite", { url: tile.url, index: pinnedIndex + 1 })));
        items.push(item("Unpin", () => send("unpinSite", { url: tile.url })));
    } else {
        items.push(item("Pin to the New Tab", () => send("pinSite", { url: tile.url, title: tile.title })));
        // NB: A pinned site is taken off with Unpin, which a removed site couldn't bring back.
        items.push(item("Don't show this site", () => send("hideSite", { url: tile.url })));
    }

    const menu = element("div", { className: "menu", role: "menu", "aria-label": `${tile.title} options` }, items);
    const tileNode = button.closest(".tile");
    const box = tileNode.getBoundingClientRect();
    const root = document.getElementById("newtab").getBoundingClientRect();
    menu.style.top = `${box.bottom - root.top + 4}px`;
    menu.style.left = `${Math.max(0, Math.min(box.left - root.left, root.width - 200))}px`;
    document.getElementById("newtab").append(menu);
    button.setAttribute("aria-expanded", "true");
    state.openMenu = { menu, button, index };
    menu.querySelector("button")?.focus();
}

function renderTiles() {
    const container = document.getElementById("tiles");
    const tiles = state.page.showSites ? state.page.tiles ?? [] : [];
    container.replaceChildren();
    container.hidden = tiles.length === 0;
    tiles.forEach((tile, index) => {
        const menuButton = element("button", {
            type: "button",
            className: "tile-menu-button",
            "aria-label": `Options for ${tile.title}`,
            "aria-haspopup": "menu",
            "aria-expanded": "false",
            text: "⋯",
            onClick: event => {
                event.preventDefault();
                event.stopPropagation();
                if (state.openMenu?.button === menuButton) closeMenu();
                else openTileMenu(tile, menuButton, index);
            },
        });
        const icon = favicon(
            tile.faviconBase64Png,
            () => element("span", { className: "tile-letter", style: `background-color: ${colorFor(tile.site || tile.url)}`, text: firstLetter(tile.title || tile.site) })
        );
        const shortcut = index < TILE_SHORTCUT_COUNT ? ` (Alt+${index + 1})` : "";
        container.append(
            element(
                "a",
                {
                    className: "tile",
                    href: tile.url,
                    title: `${tile.title}${tile.pinned ? ", pinned" : ""}${shortcut}`,
                    onClick: event => {
                        if (wantsNewTab(event)) {
                            event.preventDefault();
                            go(tile.url, true);
                        }
                    },
                    // A middle click fires auxclick, not click.
                    onAuxclick: event => {
                        if (event.button !== 1) return;
                        event.preventDefault();
                        go(tile.url, true);
                    },
                },
                [
                    tile.pinned ? element("span", { className: "tile-pin", "aria-label": "Pinned" }) : null,
                    element("span", { className: "tile-icon" }, icon),
                    element("span", { className: "tile-title", text: tile.title }),
                    menuButton,
                ]
            )
        );
    });

    const restore = document.getElementById("restore-sites");
    const hidden = state.page.showSites ? state.page.hiddenSiteCount ?? 0 : 0;
    restore.hidden = hidden === 0;
    restore.textContent = hidden === 1 ? "Show the 1 site you removed" : `Show the ${hidden} sites you removed`;
}

// Jump to.

function renderJumpTo() {
    const section = document.getElementById("jump-to-section");
    section.hidden = !state.page.showJumpTo;
    if (section.hidden) return;
    const container = document.getElementById("jump-to");
    const link = (href, label, icon) => element("a", { className: "jump-button", href }, [svg(ICONS[icon]), label]);
    const buttons = [
        link("about:bookmarks", "Bookmarks", "bookmarks"),
        link("about:history", "History", "history"),
        link("about:downloads", "Downloads", "downloads"),
    ];
    if (state.page.passwordsAvailable)
        buttons.push(
            element("button", { type: "button", className: "jump-button", onClick: () => send("openPasswords") }, [svg(ICONS.passwords), "Passwords"])
        );
    container.replaceChildren(...buttons);
}

// Pick up where you left off.

function timeAgo(milliseconds) {
    const minutes = Math.max(0, Math.round((Date.now() - milliseconds) / 60000));
    if (minutes < 1) return "just now";
    if (minutes < 60) return `${minutes}m`;
    const hours = Math.round(minutes / 60);
    if (hours < 24) return `${hours}h`;
    const days = Math.round(hours / 24);
    return days === 1 ? "yesterday" : `${days}d`;
}

function renderPickUp() {
    const section = document.getElementById("pick-up-section");
    const container = document.getElementById("pick-up");
    container.replaceChildren();
    if (!state.page.showPickUp) {
        section.hidden = true;
        return;
    }

    const closed = state.page.recentlyClosed ?? [];
    if (closed.length > 0) {
        container.append(
            element("div", { className: "card" }, [
                element("h3", { text: "Recently closed" }),
                ...closed.map(unit => {
                    const icon = favicon(unit.faviconBase64Png, () => svg(ICONS.page));
                    const label = unit.wasWindow ? `Window with ${unit.tabCount} tab${unit.tabCount === 1 ? "" : "s"}: ${unit.title}` : unit.title;
                    return element(
                        "button",
                        { type: "button", className: "row", title: `Reopen ${unit.url}`, onClick: () => send("reopenClosed", { id: unit.id }) },
                        [
                            element("span", { className: "row-icon" }, icon),
                            element("span", { className: "row-text", text: label }),
                            element("span", { className: "row-note", text: timeAgo(unit.closedAt) }),
                        ]
                    );
                }),
            ])
        );
    }

    const others = state.page.workspaces?.others ?? [];
    if (others.length > 0) {
        const current = state.page.workspaces.current;
        container.append(
            element("div", { className: "card" }, [
                element("h3", { text: current ? `Other workspaces (you're in ${current})` : "Other workspaces" }),
                ...others.map(workspace =>
                    element("button", { type: "button", className: "row", onClick: () => send("switchWorkspace", { slot: workspace.slot }) }, [
                        element("span", { className: "workspace-dot", style: `background-color: ${colorFor(workspace.name)}` }),
                        element("span", { className: "row-text", text: workspace.name }),
                        element("span", { className: "row-note", text: "Switch" }),
                    ])
                ),
            ])
        );
    }
    section.hidden = container.childElementCount === 0;
}

// The page.

function buildPage() {
    const root = element("main", { id: "newtab" }, [
        element("h1", { className: "visually-hidden", text: "New Tab" }),
        element("div", { className: "search", role: "search" }, [
            element("div", { className: "search-box" }, [
                element("button", {
                    type: "button",
                    id: "engine-chip",
                    className: "engine-chip",
                    "aria-haspopup": "listbox",
                    "aria-expanded": "false",
                    onClick: event => {
                        event.stopPropagation();
                        if (state.popup === "engines") closePopup();
                        else openPopup("engines");
                    },
                }),
                element("input", {
                    id: "search-input",
                    className: "search-input",
                    type: "text",
                    role: "combobox",
                    autocomplete: "off",
                    spellcheck: "false",
                    "aria-label": "Search or type an address",
                    "aria-autocomplete": "list",
                    "aria-controls": "search-popup",
                    "aria-expanded": "false",
                    onKeyDown: onSearchKeyDown,
                    onInput: () => {
                        takeKeyword();
                        state.selectedIndex = -1;
                        requestSuggestions();
                    },
                    onFocus: () => {
                        if (input().value.trim()) openPopup("suggestions");
                    },
                }),
                element("span", { className: "key", "aria-hidden": "true", text: "Tab ⇥ engine" }),
            ]),
            element("div", { id: "search-popup", className: "popup", hidden: true }),
        ]),
        element("p", { id: "search-hint", className: "search-hint" }),
        element("nav", { id: "tiles", className: "tiles", "aria-label": "Frequently visited sites", hidden: true }),
        element("button", { id: "restore-sites", className: "restore-sites", type: "button", hidden: true, onClick: () => send("showAllSites") }),
        element("section", { id: "jump-to-section", "aria-labelledby": "jump-to-title", hidden: true }, [
            element("h2", { id: "jump-to-title", className: "section-title", text: "Jump to" }),
            element("nav", { id: "jump-to", className: "jump-to" }),
        ]),
        element("section", { id: "pick-up-section", "aria-labelledby": "pick-up-title", hidden: true }, [
            element("h2", { id: "pick-up-title", className: "section-title", text: "Pick up where you left off" }),
            element("div", { id: "pick-up", className: "pick-up" }),
        ]),
        element("p", { id: "private-note", className: "private-note", hidden: true, text: "This is a private window. Nothing you do here is kept in your history." }),
        element("a", { className: "customize", href: "about:settings#superbird", text: "Customize" }),
    ]);
    document.body.append(root);
}

function renderHint() {
    const hint = document.getElementById("search-hint");
    const fallback = defaultEngine();
    const preferred = ["Google", "Kagi", "Brave", "DuckDuckGo", "Bing"];
    const rank = engine => (preferred.includes(engine.name) ? preferred.indexOf(engine.name) : preferred.length);
    const examples = engines()
        .filter(engine => engine.name !== fallback?.name)
        .sort((left, right) => rank(left) - rank(right))
        .slice(0, 3)
        .map(engine => `@${keywordFor(engine)}`);
    hint.replaceChildren();
    if (!fallback || examples.length === 0) {
        hint.hidden = true;
        return;
    }
    hint.hidden = false;
    hint.append(`Searching ${fallback.name}. Start with `);
    examples.forEach((example, index) => {
        if (index > 0) hint.append(", ");
        hint.append(element("b", { text: example }));
    });
    hint.append(" or press ", element("span", { className: "key", text: "Tab" }), " as you type to search somewhere else just this once.");
}

function render() {
    if (!state.page?.enabled) {
        document.getElementById("newtab")?.remove();
        return;
    }
    if (!document.getElementById("newtab")) buildPage();
    renderEngineChip();
    renderHint();
    renderTiles();
    renderJumpTo();
    renderPickUp();
    document.getElementById("private-note").hidden = !state.page.private;
    renderPopup();
}

document.addEventListener("WebUILoaded", () => {
    lastLoad = Date.now();
    send("load");
});

document.addEventListener("WebUIMessage", event => {
    const { name, data } = event.detail;
    if (name === "state") {
        const firstLoad = !state.loaded;
        state.loaded = true;
        state.page = data;
        if (state.oneOffEngine && !engines().some(engine => engine.name === state.oneOffEngine.name)) state.oneOffEngine = null;
        render();
        if (firstLoad && data.enabled && document.activeElement === document.body) input()?.focus({ preventScroll: true });
    } else if (name === "suggestions") {
        if (data.requestId !== state.requestId || data.query !== input()?.value) return;
        state.suggestions = { local: data.local ?? [], remote: data.remote ?? [] };
        if (state.selectedIndex >= suggestionRows().length) state.selectedIndex = -1;
        if (document.activeElement === input() || state.popup === "suggestions") openPopup("suggestions");
    }
});

document.addEventListener("click", event => {
    if (state.openMenu && !state.openMenu.menu.contains(event.target)) closeMenu();
    if (state.popup && !event.target.closest?.(".search")) closePopup();
});

document.addEventListener("keydown", event => {
    if (event.key === "Escape" && state.openMenu) {
        const button = state.openMenu.button;
        closeMenu();
        button.focus();
        return;
    }
    // Escape in the field is handled there; elsewhere, such as on the engine chip, it closes the popup.
    if (event.key === "Escape" && state.popup && event.target !== input()) {
        closePopup();
        input().focus();
        return;
    }
    // Alt+1 to Alt+8 open the first eight sites.
    if (event.altKey && !event.metaKey && !event.ctrlKey && /^Digit[1-8]$/.test(event.code) && state.page?.showSites) {
        const tile = state.page.tiles?.[Number(event.code.slice(5)) - 1];
        if (tile) {
            event.preventDefault();
            go(tile.url, event.shiftKey);
        }
    }
});

// What the page shows can change while it waits in a background tab: tabs close, sites get visited.
// NB: Reading history takes a moment, so switching back and forth between tabs reads it at most every half minute.
const REFRESH_INTERVAL_MS = 30000;
let lastLoad = 0;
document.addEventListener("visibilitychange", () => {
    if (document.visibilityState !== "visible" || !state.loaded || Date.now() - lastLoad < REFRESH_INTERVAL_MS) return;
    lastLoad = Date.now();
    send("load");
});
