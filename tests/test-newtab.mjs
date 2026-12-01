// Characterization tests for the New Tab page script (overlay/Base/res/ladybird/about-pages/newtab/newtab.js).
// They run its pure helpers in a sandbox with a stub document, and pin how they behave today.

import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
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
    assert.equal(address("1.2.3.4"), null);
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

console.log(`test-newtab: ${count} groups passed`);
