// Characterization tests for the New Tab page script (overlay/Base/res/ladybird/about-pages/newtab/newtab.js).
// They run its pure helpers in a sandbox with a stub document, and pin how they behave today.

import assert from "node:assert/strict";
import { readFileSync, writeFileSync } from "node:fs";
import { dirname, join } from "node:path";
import { fileURLToPath } from "node:url";
import vm from "node:vm";

const root = join(dirname(fileURLToPath(import.meta.url)), "..");
const source = readFileSync(join(root, "overlay/Base/res/ladybird/about-pages/newtab/newtab.js"), "utf8");

function sandbox() {
    const sent = [];
    const field = { value: "", placeholder: "", setAttribute() {}, removeAttribute() {}, focus() {} };
    const context = {
        sent,
        field,
        window: { location: { href: "" } },
        ladybird: { sendMessage: (name, data) => sent.push({ name, data }) },
        document: {
            addEventListener() {},
            getElementById: id => (id === "search-input" ? field : null),
        },
        setTimeout: () => 0,
        clearTimeout() {},
        Date,
    };
    vm.createContext(context);
    vm.runInContext(source, context);
    const run = code => vm.runInContext(code, context);
    return { context, run, sent, field };
}


// A small stand-in for the DOM, enough for the page to render into and to print what it rendered.
class FakeNode {
    constructor(tag, ownerDocument, namespace = null) {
        this.tagName = tag;
        this.namespace = namespace;
        this.ownerDocument = ownerDocument;
        this.attributes = new Map();
        this.children = [];
        this.parent = null;
        this.listeners = [];
        this.dataset = {};
        this.style = {};
        this.className = "";
        this.value = "";
        this.placeholder = "";
        const node = this;
        this.classList = {
            toggle(name, force) {
                const names = new Set(node.className.split(" ").filter(Boolean));
                if (force ?? !names.has(name)) names.add(name);
                else names.delete(name);
                node.className = [...names].join(" ");
            },
        };
    }
    get hidden() {
        return this.attributes.has("hidden");
    }
    set hidden(value) {
        if (value) this.attributes.set("hidden", "");
        else this.attributes.delete("hidden");
    }
    get id() {
        return this.attributes.get("id") ?? "";
    }
    set textContent(text) {
        this.replaceChildren(new FakeText(text));
    }
    get textContent() {
        return this.children.map(child => child.textContent).join("");
    }
    get childElementCount() {
        return this.children.filter(child => child instanceof FakeNode).length;
    }
    setAttribute(name, value) {
        this.attributes.set(name, String(value));
    }
    removeAttribute(name) {
        this.attributes.delete(name);
    }
    addEventListener(type, listener) {
        this.listeners.push({ type, listener });
    }
    append(...nodes) {
        for (let node of nodes) {
            if (!(node instanceof FakeNode || node instanceof FakeText)) node = new FakeText(String(node));
            node.remove?.();
            node.parent = this;
            this.children.push(node);
        }
    }
    replaceChildren(...nodes) {
        for (const child of this.children) child.parent = null;
        this.children = [];
        this.append(...nodes);
    }
    remove() {
        if (!this.parent) return;
        this.parent.children = this.parent.children.filter(child => child !== this);
        this.parent = null;
    }
    contains(other) {
        for (let node = other; node; node = node.parent) if (node === this) return true;
        return false;
    }
    closest(selector) {
        const name = selector.slice(1);
        for (let node = this; node; node = node.parent) if (node.className?.split?.(" ").includes(name)) return node;
        return null;
    }
    *walk() {
        yield this;
        for (const child of this.children) if (child instanceof FakeNode) yield* child.walk();
    }
    querySelector(tag) {
        for (const node of this.walk()) if (node !== this && node.tagName === tag) return node;
        return null;
    }
    focus() {
        this.ownerDocument.activeElement = this;
    }
    getBoundingClientRect() {
        return { top: 0, left: 0, bottom: 40, width: 800 };
    }
    click(properties = {}) {
        const event = { target: this, preventDefault() {}, stopPropagation() {}, metaKey: false, ctrlKey: false, ...properties };
        for (const { type, listener } of this.listeners) if (type === "click") listener(event);
    }
    print(indent = "") {
        const attributes = [...this.attributes].map(([name, value]) => (value === "" ? ` ${name}` : ` ${name}="${value}"`)).join("");
        const className = this.className ? ` class="${this.className}"` : "";
        const data = Object.entries(this.dataset).map(([name, value]) => ` data-${name}="${value}"`).join("");
        const style = Object.entries(this.style).map(([name, value]) => ` style.${name}="${value}"`).join("");
        const listeners = this.listeners.map(({ type }) => ` on:${type}`).join("");
        const extra = this.placeholder ? ` placeholder="${this.placeholder}"` : "";
        const lines = [`${indent}<${this.tagName}${className}${attributes}${data}${style}${extra}${listeners}>`];
        for (const child of this.children) lines.push(child.print(indent + "  "));
        return lines.join("\n");
    }
}

class FakeText {
    constructor(text) {
        this.textContent = text;
        this.parent = null;
    }
    remove() {
        if (!this.parent) return;
        this.parent.children = this.parent.children.filter(child => child !== this);
        this.parent = null;
    }
    print(indent) {
        return `${indent}"${this.textContent}"`;
    }
}

function domSandbox() {
    const sent = [];
    const listeners = {};
    const document = {
        activeElement: null,
        addEventListener: (type, listener) => (listeners[type] ??= []).push(listener),
        createElement: tag => new FakeNode(tag, document),
        createElementNS: (namespace, tag) => new FakeNode(tag, document, namespace),
        createTextNode: text => new FakeText(text),
        getElementById: id => {
            for (const node of document.body.walk()) if (node.id === id) return node;
            return null;
        },
        visibilityState: "visible",
    };
    document.body = new FakeNode("body", document);
    document.activeElement = document.body;
    const context = {
        document,
        Node: FakeNode,
        window: { location: { href: "" } },
        ladybird: { sendMessage: (name, data) => sent.push({ name, data: JSON.parse(JSON.stringify(data)) }) },
        setTimeout: callback => (callback(), 1),
        clearTimeout() {},
        Date: { now: () => 1_800_000_000_000 },
    };
    vm.createContext(context);
    vm.runInContext(source, context);
    const fire = (type, event = {}) => (listeners[type] ?? []).forEach(listener => listener(event));
    const message = (name, data) => fire("WebUIMessage", { detail: { name, data } });
    return { context, document, sent, fire, message, run: code => vm.runInContext(code, context) };
}

const ENGINES = [
    { name: "DuckDuckGo", queryUrl: "https://duckduckgo.com/?q=%s", hasSuggestions: true },
    { name: "Google", queryUrl: "https://www.google.com/search?q=%s&x=%s", hasSuggestions: true },
    { name: "Kagi", queryUrl: "https://kagi.com/search?q=%s", hasSuggestions: false },
    { name: "My Engine", queryUrl: "https://mine.example/?q=%s", hasSuggestions: false },
    { name: "Mojo Search", queryUrl: "https://mojo.example/?q=%s", hasSuggestions: false },
    { name: "Mymy", queryUrl: "https://mymy.example/?q=%s", hasSuggestions: false },
    { name: "!!!", queryUrl: "https://bang.example/?q=%s", hasSuggestions: false },
];

function withEngines(defaultEngine = "Google") {
    const box = sandbox();
    box.context.page = { enabled: true, engines: ENGINES, defaultEngine, suggestions: true };
    box.run("state.page = page");
    return box;
}

let count = 0;
function test(name, body) {
    body();
    ++count;
}

test("addressFor", () => {
    const { run } = sandbox();
    const address = text => run(`addressFor(${JSON.stringify(text)})`);
    assert.equal(address(""), null);
    assert.equal(address("   "), null);
    assert.equal(address("two words"), null);
    assert.equal(address("HTTPS://Example.com"), "HTTPS://Example.com");
    assert.equal(address("  about:settings  "), "about:settings");
    assert.equal(address("file:///tmp/x"), "file:///tmp/x");
    assert.equal(address("javascript:alert(1)"), null);
    assert.equal(address("localhost"), "http://localhost");
    assert.equal(address("LOCALHOST:8080/x"), "http://LOCALHOST:8080/x");
    assert.equal(address("localhost#top"), "http://localhost#top");
    assert.equal(address("example.com"), "https://example.com");
    assert.equal(address("example.com?x=1"), "https://example.com?x=1");
    assert.equal(address("sub.example.co.uk:8443/path"), "https://sub.example.co.uk:8443/path");
    assert.equal(address("readme.md"), "https://readme.md");
    assert.equal(address("main.py"), "https://main.py");
    assert.equal(address("1.2.3.4"), "https://1.2.3.4");
    assert.equal(address("192.168.1.1"), "http://192.168.1.1");
    assert.equal(address("10.0.0.2:8080/admin"), "http://10.0.0.2:8080/admin");
    assert.equal(address("010.0.0.1"), null);
    assert.equal(address("999.1.1.1"), null);
    assert.equal(address("255.255.255.255"), "https://255.255.255.255");
    assert.equal(address("example.c"), null);
    assert.equal(address("example"), null);
    assert.equal(address("a_b.example"), "https://a_b.example");
});

test("firstLetter and colorFor", () => {
    const { run } = sandbox();
    assert.equal(run(`firstLetter("www.github.com")`), "G");
    assert.equal(run(`firstLetter("")`), "?");
    assert.equal(run(`firstLetter(undefined)`), "?");
    assert.equal(run(`firstLetter("www.")`), "?");
    assert.equal(run(`firstLetter("élan")`), "É");
    assert.equal(run(`firstLetter("😀x")`), "😀");
    assert.equal(run(`colorFor("github.com")`), run(`colorFor("github.com")`));
    assert.ok(run(`FALLBACK_COLORS.includes(colorFor("anything"))`));
    assert.equal(run(`colorFor("")`), "#4a77d4");
    assert.equal(run(`colorFor("a")`), run(`FALLBACK_COLORS[97 % 8]`));
});

test("timeAgo", () => {
    const { run } = sandbox();
    const ago = minutes => run(`timeAgo(Date.now() - ${minutes * 60000})`);
    assert.equal(ago(0), "just now");
    assert.equal(ago(-5), "just now");
    assert.equal(ago(0.4), "just now");
    assert.equal(ago(1), "1m");
    assert.equal(ago(59), "59m");
    assert.equal(ago(60), "1h");
    assert.equal(ago(90), "2h");
    assert.equal(ago(23 * 60), "23h");
    assert.equal(ago(24 * 60), "yesterday");
    assert.equal(ago(35 * 60), "yesterday");
    assert.equal(ago(36 * 60), "2d");
    assert.equal(ago(30 * 24 * 60), "30d");
});

test("engines and keywords", () => {
    const { run } = withEngines();
    assert.equal(run("defaultEngine().name"), "Google");
    assert.equal(run("currentEngine().name"), "Google");
    assert.equal(run(`keywordFor(engines()[0])`), "d");
    assert.equal(run(`keywordFor(engines()[1])`), "g");
    // Custom engines take the shortest unused start of their compact name, in list order.
    assert.equal(run(`keywordFor(engines()[3])`), "my");
    assert.equal(run(`keywordFor(engines()[4])`), "mo");
    assert.equal(run(`keywordFor(engines()[5])`), "mym");
    assert.equal(run(`keywordFor(engines()[6])`), "!");
    assert.equal(run(`compactName(engines()[3])`), "myengine");
    assert.equal(run(`engineForKeyword("G")?.name`), "Google");
    assert.equal(run(`engineForKeyword("duck")?.name`), "DuckDuckGo");
    assert.equal(run(`engineForKeyword("mo")?.name`), "Mojo Search");
    assert.equal(run(`engineForKeyword("myen")?.name`), "My Engine");
    assert.equal(run(`engineForKeyword("")`), null);
    assert.equal(run(`engineForKeyword("zzz")`), null);
    assert.equal(run(`searchUrl(engines()[1], "a b&c")`), "https://www.google.com/search?q=a%20b%26c&x=a%20b%26c");
});

test("keywords for repeated and unlisted engines", () => {
    const box = sandbox();
    box.context.page = {
        engines: [
            { name: "Alpha", queryUrl: "%s" },
            { name: "Alpha", queryUrl: "%s?2" },
            { name: "Alps", queryUrl: "%s" },
            { name: "Google", queryUrl: "%s" },
            { name: "Gopher", queryUrl: "%s" },
        ],
    };
    box.run("state.page = page");
    const keywords = box.run("engines().map(keywordFor).join(' ')");
    assert.equal(keywords, "a a al g go");
    // An engine the list doesn't have avoids every listed engine's keyword.
    assert.equal(box.run(`keywordFor({ name: "Alpine" })`), "alp");
    assert.equal(box.run(`keywordFor({ name: "Zed" })`), "z");
    // A name that is also an Object.prototype key is a plain name.
    assert.equal(box.run(`keywordFor({ name: "constructor" })`), "c");
});

test("default engine fallbacks", () => {
    let box = withEngines("Missing");
    assert.equal(box.run("defaultEngine().name"), "DuckDuckGo");
    box = sandbox();
    assert.equal(box.run("defaultEngine()"), null);
    box.context.page = { engines: [{ name: "X", queryUrl: "%s" }] };
    box.run("state.page = page");
    assert.equal(box.run("defaultEngine().name"), "X");
});

test("one-off engine", () => {
    const { run } = withEngines();
    run(`setOneOffEngine(engines()[1])`);
    assert.equal(run("state.oneOffEngine"), null);
    run(`setOneOffEngine(engines()[2])`);
    assert.equal(run("currentEngine().name"), "Kagi");
    assert.equal(run(`typedAddress("example.com")`), null);
    run("cycleEngine(1)");
    assert.equal(run("currentEngine().name"), "My Engine");
    run("cycleEngine(-1); cycleEngine(-1)");
    assert.equal(run("state.oneOffEngine"), null);
    run("cycleEngine(-1)");
    assert.equal(run("currentEngine().name"), "DuckDuckGo");
    run("cycleEngine(-1)");
    assert.equal(run("currentEngine().name"), "!!!");
});

test("typing a keyword", () => {
    const { run, field } = withEngines();
    field.value = "@k cats";
    run("takeKeyword()");
    assert.equal(field.value, "cats");
    assert.equal(run("currentEngine().name"), "Kagi");
    field.value = "@nothing cats";
    run("takeKeyword()");
    assert.equal(field.value, "@nothing cats");
    field.value = "@k";
    run("takeKeyword()");
    assert.equal(field.value, "@k");
});

test("suggestion rows", () => {
    const { run, field } = withEngines();
    field.value = "  example.com ";
    run(`state.suggestions = { local: [{ url: "https://example.com/", title: "Example" }], remote: ["Example.com", "example.com login"] }`);
    const rows = run("suggestionRows()");
    assert.deepEqual(
        Array.from(rows, row => row.kind),
        ["address", "search", "search", "page"]
    );
    assert.equal(rows[0].url, "https://example.com");
    assert.equal(rows[0].text, "example.com");
    assert.equal(rows[2].text, "example.com login");
    assert.equal(rows[1].engine.name, "Google");

    field.value = "";
    assert.deepEqual(
        Array.from(run("suggestionRows()"), row => row.kind),
        ["page"]
    );
});

test("submitting", () => {
    const { run, field, sent, context } = withEngines();
    field.value = "example.com";
    run("submitSearch()");
    assert.equal(context.window.location.href, "https://example.com");

    field.value = " cats ";
    run("submitSearch({ inNewTab: true })");
    assert.deepEqual(JSON.parse(JSON.stringify(sent.at(-1))), {
        name: "openInNewTab",
        data: { url: "https://www.google.com/search?q=cats&x=cats" },
    });
    assert.equal(field.value, "");

    field.value = "example.com";
    run("submitSearch({ forceSearch: true })");
    assert.equal(context.window.location.href, "https://www.google.com/search?q=example.com&x=example.com");

    field.value = "example.com";
    run("submitSearch({ engine: engines()[0] })");
    assert.equal(context.window.location.href, "https://duckduckgo.com/?q=example.com");

    const before = sent.length;
    field.value = "   ";
    run("submitSearch({ inNewTab: true })");
    assert.equal(sent.length, before);

    run(`activateRow({ kind: "page", entry: { url: "https://p.example/" } }, true)`);
    assert.equal(sent.at(-1).data.url, "https://p.example/");
    run(`activateRow({ kind: "address", text: "x.example", url: "https://x.example" }, false)`);
    assert.equal(context.window.location.href, "https://x.example");
});

const NOW = 1_800_000_000_000;
const STATE = {
    enabled: true,
    private: false,
    engines: ENGINES,
    defaultEngine: "Google",
    suggestions: true,
    showSites: true,
    showJumpTo: true,
    showPickUp: true,
    tiles: [
        { url: "https://pinned.example/", title: "Pinned", site: "pinned.example", pinned: true, faviconBase64Png: "" },
        { url: "https://second.example/x", title: "Second", site: "second.example", pinned: true, faviconBase64Png: "AAAA" },
        { url: "https://github.com/", title: "GitHub", site: "github.com", pinned: false, faviconBase64Png: "" },
        ...Array.from({ length: 7 }, (_, index) => ({ url: `https://s${index}.example/`, title: `S${index}`, site: `s${index}.example`, pinned: false, faviconBase64Png: "" })),
    ],
    hiddenSiteCount: 2,
    passwordsAvailable: true,
    recentlyClosed: [
        { id: 4, url: "https://closed.example/", title: "Closed", tabCount: 1, wasWindow: false, closedAt: NOW - 5 * 60000, faviconBase64Png: "BBBB" },
        { id: 5, url: "https://win.example/", title: "Win", tabCount: 3, wasWindow: true, closedAt: NOW - 3 * 3600000, faviconBase64Png: "" },
    ],
    workspaces: { current: "Home", others: [{ slot: 1, name: "Work" }] },
};

function snapshot(steps) {
    const box = domSandbox();
    const prints = [];
    for (const [label, step] of steps) {
        step(box);
        prints.push(`## ${label}\n${box.document.body.print()}\nsent: ${JSON.stringify(box.sent.splice(0))}\nhref: ${box.context.window.location.href}`);
    }
    return prints.join("\n\n");
}

test("render snapshot", () => {
    const input = box => box.document.getElementById("search-input");
    const key = (box, properties) => {
        const event = { preventDefault() {}, metaKey: false, ctrlKey: false, altKey: false, shiftKey: false, ...properties };
        input(box).listeners.filter(each => each.type === "keydown").forEach(each => each.listener(event));
    };
    const type = (box, text) => {
        input(box).focus();
        input(box).value = text;
        input(box).listeners.filter(each => each.type === "input").forEach(each => each.listener({}));
    };
    const output = snapshot([
        ["blank before load", box => box.fire("WebUILoaded")],
        ["disabled", box => box.message("state", { enabled: false, private: false })],
        ["loaded", box => box.message("state", STATE)],
        [
            "typing",
            box => {
                type(box, "example.com");
                box.message("suggestions", {
                    requestId: 1,
                    query: "example.com",
                    local: [{ url: "https://example.com/a", title: "A", bookmarked: true, faviconBase64Png: "CCCC" }, { url: "https://example.com/b", title: "", bookmarked: false, faviconBase64Png: "" }],
                    remote: ["example.com", "example co"],
                });
            },
        ],
        ["arrow down twice", box => (key(box, { key: "ArrowDown" }), key(box, { key: "ArrowDown" }))],
        ["tab to the next engine", box => key(box, { key: "Tab" })],
        ["enter", box => key(box, { key: "Enter" })],
        ["engines popup", box => box.document.getElementById("engine-chip").click()],
        ["pick an engine", box => box.document.getElementById("search-popup").children[3].click()],
        ["keyword", box => type(box, "@")],
        ["escape", box => (key(box, { key: "Escape" }), key(box, { key: "Escape" }), key(box, { key: "Escape" }))],
        ["tile menu (pinned)", box => box.document.getElementById("tiles").children[1].children.at(-1).click()],
        ["move left", box => box.document.getElementById("newtab").children.at(-1).children[1].click()],
        ["tile menu (frequent)", box => box.document.getElementById("tiles").children[2].children.at(-1).click()],
        ["hide site", box => box.document.getElementById("newtab").children.at(-1).children.at(-1).click()],
        ["alt+3", box => box.fire("keydown", { key: "3", code: "Digit3", altKey: true, shiftKey: true, preventDefault() {} })],
        ["passwords, reopen, switch", box => {
            box.document.getElementById("jump-to").children[3].click();
            box.document.getElementById("pick-up").children[0].children[2].click();
            box.document.getElementById("pick-up").children[1].children[1].click();
        }],
        ["private", box => box.message("state", { ...STATE, private: true, showSites: false, recentlyClosed: undefined, workspaces: { others: [] }, engines: [ENGINES[0]], defaultEngine: "DuckDuckGo" })],
    ]);
    const expectedPath = join(root, "tests/test-newtab.snapshot");
    if (process.env.UPDATE_SNAPSHOT) writeFileSync(expectedPath, output);
    assert.equal(output, readFileSync(expectedPath, "utf8"));
});

console.log(`test-newtab: ${count} groups passed`);
