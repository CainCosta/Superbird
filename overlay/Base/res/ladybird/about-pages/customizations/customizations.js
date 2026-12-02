/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// Superbird's Themes and Scripts page. The Themes and Scripts module answers it through the WebUI bridge
// (`ladybird.sendMessage` out, "WebUIMessage" events in). Without the module there is no bridge, and the page stays blank.

const THEME_TEMPLATE = site => `/* ==UserStyle==
@name Theme for ${site}
@namespace superbird.local
@version 1.0.0
@description Describe what this theme does.
==/UserStyle== */

@-moz-document domain("${site}") {
    /* Rules here apply only on ${site}. */
    body {
        /* background-color: #fafafa; */
    }
}
`;

const SCRIPT_TEMPLATE = site => `// ==UserScript==
// @name         Script for ${site}
// @namespace    superbird.local
// @version      1.0.0
// @description  Describe what this script does.
// @match        *://${site}/*
// @run-at       document-idle
// @grant        none
// ==/UserScript==

(function () {
    "use strict";
    // The script runs inside the page, as the page's own code would.
})();
`;

const state = {
    items: [],
    pending: null,
    // The item open in the editor, or a new file with id null.
    editing: null,
    note: null,
};

function send(name, data = {}) {
    if (typeof ladybird !== "undefined") ladybird.sendMessage(name, data);
}

function element(tag, properties = {}, children = []) {
    const node = document.createElement(tag);
    for (const [key, value] of Object.entries(properties)) {
        if (key === "class") node.className = value;
        else if (key.startsWith("on")) node.addEventListener(key.slice(2), value);
        else if (value !== undefined && value !== null && value !== false) node.setAttribute(key, value === true ? "" : value);
    }
    for (const child of [].concat(children)) {
        if (child === null || child === undefined || child === false) continue;
        node.append(child.nodeType ? child : document.createTextNode(String(child)));
    }
    return node;
}

function siteOf(address) {
    try {
        return new URL(address).hostname || "example.com";
    } catch {
        return "example.com";
    }
}

function when(milliseconds) {
    return new Date(milliseconds).toLocaleString();
}

// Who made a change: "you", or an AI app by its name.
function makerName(madeBy) {
    return madeBy.replace(/^ai:/, "");
}

function describeSites(sites) {
    if (!sites.length) return "No sites";
    return sites.join(", ");
}

function renderPending() {
    const pending = state.pending;
    if (!pending) return null;
    if (pending.error && !pending.name) {
        return element("section", { class: "review", id: "review" }, [
            element("h2", {}, "This file could not be installed"),
            element("p", {}, pending.error),
            element("p", { class: "muted" }, pending.address),
            element("div", { class: "actions" }, [element("button", { onclick: () => send("cancelPending") }, "Close")]),
        ]);
    }
    const kind = pending.kind === "theme" ? "theme" : "script";
    const children = [
        element("h2", {}, `Install this ${kind}?`),
        element("p", {}, [element("span", { class: "name" }, pending.name || "Unnamed"), pending.version ? ` ${pending.version}` : "", pending.author ? ` by ${pending.author}` : ""]),
        pending.description ? element("p", { class: "muted" }, pending.description) : null,
        element("p", {}, ["Runs on: ", describeSites(pending.sites ?? [])]),
        kind === "script" && pending.libraries?.length
            ? element("p", {}, ["It also loads these libraries, which Superbird reads now and keeps:", element("br"), pending.libraries.join(", ")])
            : null,
        kind === "script"
            ? element("p", { class: "muted" }, "A script runs inside the pages it names with the page's own access: it can read and change anything on them, including what you type there, such as passwords, and send it elsewhere. It cannot reach your bookmarks, your files or other sites. Install only scripts you trust.")
            : element("p", { class: "muted" }, "A theme only changes how the pages it names look."),
        pending.replaces ? element("p", {}, "You already have one with this name. Installing replaces it, and the old version stays in its versions.") : null,
        pending.error ? element("p", { class: "note error" }, pending.error) : null,
        element("details", {}, [element("summary", {}, "Show the file"), element("textarea", { readonly: true }, pending.source)]),
        element("div", { class: "actions" }, [
            element("button", { class: "primary", disabled: !!pending.error, onclick: () => send("installPending", { id: pending.id }) }, "Install"),
            element("button", { onclick: () => send("cancelPending") }, "Cancel"),
        ]),
    ];
    return element("section", { class: "review", id: "review" }, children);
}

function renderList() {
    const list = element("div", { class: "list" });
    if (!state.items.length) {
        list.append(element("div", { class: "empty" }, "Nothing yet. Make a theme or a script, or open a .user.css or .user.js address to install one."));
        return list;
    }
    for (const item of state.items) {
        const toggle = element("input", {
            type: "checkbox",
            checked: item.enabled,
            "aria-label": `Turn ${item.name} on or off`,
            onclick: event => event.stopPropagation(),
            onchange: event => send("setEnabled", { id: item.id, enabled: event.target.checked }),
        });
        const title = element("div", {}, [
            element("span", { class: "name" }, item.name || "Unnamed"),
            element("span", { class: "badge" }, item.kind === "theme" ? "Theme" : "Script"),
            item.madeBy && item.madeBy !== "you" ? element("span", { class: "badge" }, `by ${makerName(item.madeBy)}`) : null,
        ]);
        const row = element(
            "div",
            { class: "row" + (state.editing?.id === item.id ? " selected" : ""), onclick: () => openItem(item.id) },
            [toggle, element("div", {}, [title, element("div", { class: "sites" }, item.error ? item.error : describeSites(item.sites))]), element("span", { class: "muted" }, item.version)]
        );
        list.append(row);
    }
    return list;
}

function renderEditor() {
    const editing = state.editing;
    if (!editing) return null;
    const area = element("textarea", { id: "source", spellcheck: "false", oninput: event => (editing.source = event.target.value) }, editing.source);
    const children = [
        element("h2", {}, editing.id === null ? (editing.kind === "theme" ? "New theme" : "New script") : "Edit"),
        area,
        element("div", { class: "actions" }, [
            element("button", { class: "primary", onclick: () => send("save", { id: editing.id, kind: editing.kind, source: editing.source }) }, "Save"),
            element("button", { onclick: () => send("try", { id: editing.id, kind: editing.kind, source: editing.source }) }, "Try it"),
            element("button", { onclick: () => send("stopTry") }, "Stop trying"),
            editing.id !== null ? element("button", { onclick: () => send("export", { id: editing.id }) }, "Export") : null,
            editing.id !== null
                ? element("button", { class: "danger", onclick: () => confirm("Delete this and all its versions?") && removeItem(editing.id) }, "Delete")
                : null,
            element("button", { onclick: () => { state.editing = null; render(); } }, "Close"),
        ]),
    ];
    if (editing.versions?.length) {
        const versions = element("div", { class: "versions" }, [element("h2", {}, "Versions")]);
        for (const version of editing.versions) {
            versions.append(
                element("div", { class: "version" }, [
                    element("span", {}, `${when(version.madeAt)} · ${makerName(version.madeBy)}`),
                    element("button", { onclick: () => send("restore", { id: editing.id, versionId: version.id }) }, "Restore"),
                ])
            );
        }
        children.push(versions);
    }
    return element("section", { class: "editor", id: "editor" }, children);
}

function removeItem(id) {
    send("remove", { id });
    state.editing = null;
}

function openItem(id) {
    state.editing = { id, kind: state.items.find(item => item.id === id)?.kind ?? "theme", source: "", versions: [] };
    send("get", { id });
    render();
}

function newFile(kind, site = "example.com") {
    state.editing = { id: null, kind, source: kind === "theme" ? THEME_TEMPLATE(site) : SCRIPT_TEMPLATE(site), versions: [] };
    render();
    document.getElementById("source")?.focus();
}

function render() {
    // The editor's text is kept in `state`, so redrawing the list does not lose what is being typed.
    const root = document.body.querySelector("main") ?? document.body.appendChild(element("main"));
    root.replaceChildren(
        ...[
        element("h1", {}, "Themes and Scripts"),
        element("p", { class: "lede" }, "Themes restyle the sites you name. Scripts run in them. Both are kept here and apply every time you visit, whether or not an AI app is connected."),
        state.note ? element("div", { class: "note" + (state.note.isError ? " error" : "") }, state.note.message) : null,
        renderPending(),
        element("div", { class: "toolbar" }, [
            element("button", { class: "primary", onclick: () => newFile("theme") }, "New theme"),
            element("button", { onclick: () => newFile("script") }, "New script"),
        ]),
        renderList(),
        renderEditor(),
        ].filter(Boolean)
    );
}

document.addEventListener("WebUILoaded", () => send("load"));

document.addEventListener("WebUIMessage", event => {
    const { name, data } = event.detail;
    if (name === "state") {
        state.items = data.items ?? [];
        state.pending = data.pending ?? null;
        state.note = data.note ? { message: data.note, isError: false } : null;
        if (state.editing?.id !== null && state.editing && !state.items.some(item => item.id === state.editing.id)) state.editing = null;
        if (data.draft) newFile(data.draft.kind, siteOf(data.draft.site));
        else if (data.openItem !== undefined && state.items.some(item => item.id === data.openItem)) openItem(data.openItem);
        else render();
    } else if (name === "item") {
        if (state.editing && state.editing.id === data.id) {
            state.editing.source = data.source;
            state.editing.versions = data.versions;
            render();
        }
    } else if (name === "saved") {
        state.note = { message: "Saved.", isError: false };
        if (state.editing) {
            state.editing.id = data.id;
            send("get", { id: data.id });
        }
        render();
    } else if (name === "note") {
        state.note = data;
        render();
    }
});
