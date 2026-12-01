/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Superbird/JsonView.h>

#include <cstdio>
#include <string>

using Superbird::JsonView::render;

static int failures = 0;

static void check(bool condition, char const* what, int line)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL at line %d: %s\n", line, what);
        ++failures;
    }
}

#define CHECK(cond) check(cond, #cond, __LINE__)

static bool has(std::string const& haystack, std::string_view needle) { return haystack.find(needle) != std::string::npos; }

int main()
{
    {
        auto result = render(R"J({"name": "Superbird", "stars": 1.5e3, "tags": ["a", "b"], "ok": true, "none": null, "empty": {}})J");
        CHECK(result.has_value());
        auto const& r = *result;
        CHECK(r.pretty_text == "{\n  \"name\": \"Superbird\",\n  \"stars\": 1.5e3,\n  \"tags\": [\n    \"a\",\n    \"b\"\n  ],\n  \"ok\": true,\n  \"none\": null,\n  \"empty\": {}\n}\n");
        CHECK(has(r.tree_html, "<span class=\"json-count\">6 keys</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-key\">tags</span>: <span class=\"json-brace\">[</span><span class=\"json-count\">2 items</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-key\">empty</span>: <span class=\"json-brace\">{</span><span class=\"json-count\">0 keys</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-number\">1.5e3</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-bool\">true</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-null\">null</span>"));
        CHECK(has(r.tree_html, "<span class=\"json-key\">0</span>: <span class=\"json-string\">&quot;a&quot;</span>"));
    }

    // Everything from the document is escaped, keys included.
    {
        auto result = render(R"J({"<script>": "</ul><img src=x onerror=alert(1)>"})J");
        CHECK(result.has_value());
        CHECK(!has(result->tree_html, "<script>"));
        CHECK(!has(result->tree_html, "<img"));
        CHECK(has(result->tree_html, "&lt;script&gt;"));
    }

    // Escapes decode, including surrogate pairs, and re-encode in the pretty text.
    {
        auto result = render(R"J(["a\"b\\c\n", "\u00e9\ud83d\ude00", "\ud800"])J");
        CHECK(result.has_value());
        CHECK(has(result->tree_html, "a&quot;b\\c\n"));
        CHECK(has(result->tree_html, "\xC3\xA9\xF0\x9F\x98\x80"));
        CHECK(has(result->tree_html, "\xEF\xBF\xBD"));
        CHECK(has(result->pretty_text, R"J("a\"b\\c\n")J"));
    }

    // Web links become links; anything else stays text.
    {
        auto result = render(R"J(["https://ladybird.org/x?y=1&z", "javascript:alert(1)"])J");
        CHECK(result.has_value());
        CHECK(has(result->tree_html, "<a class=\"json-string\" href=\"https://ladybird.org/x?y=1&amp;z\" rel=\"noreferrer\">"));
        CHECK(!has(result->tree_html, "href=\"javascript"));
    }

    // Scalars, whitespace and a BOM.
    CHECK(render(" 42 ").has_value() && render(" 42 ")->pretty_text == "42\n");
    CHECK(render("\xEF\xBB\xBF\"x\"").has_value());

    // Invalid JSON is refused, so the page can show the raw text instead.
    for (auto bad : { "", "{", "[1,]", "{\"a\" 1}", "01", "1.", "-", "tru", "\"\x01\"", "[1] x", "{'a': 1}", "\"\\x\"", "NaN" })
        check(!render(bad).has_value(), bad, __LINE__);

    // Deep nesting is refused rather than recursed into without end.
    {
        std::string deep(100000, '[');
        CHECK(!render(deep).has_value());
        std::string ok(200, '[');
        ok += std::string(200, ']');
        CHECK(render(ok).has_value());
    }

    // A budget stops the layout before it grows without bound, and says why; without a tree, only the text is built.
    {
        using Superbird::JsonView::Failure;
        using Superbird::JsonView::Options;
        std::string nested(200, '[');
        for (int i = 0; i < 1000; ++i)
            nested += "1,";
        nested += "1";
        nested += std::string(200, ']');
        Options tight;
        tight.max_pretty_size = nested.size() * 8;
        auto result = Superbird::JsonView::render(nested, tight);
        CHECK(!result.rendering.has_value());
        CHECK(result.failure == Failure::TooLarge);

        auto deep = Superbird::JsonView::render(std::string(1000, '[') + std::string(1000, ']'), Options {});
        CHECK(!deep.rendering.has_value() && deep.failure == Failure::TooDeep);
        auto invalid = Superbird::JsonView::render("[1,]", Options {});
        CHECK(!invalid.rendering.has_value() && invalid.failure == Failure::Invalid);

        // The last value is held to the budget too, and a dropped tree's markup doesn't count against it.
        std::string ampersands = "\"" + std::string(100000, '&') + "\"";
        Options small_tree;
        small_tree.max_tree_size = 200000;
        CHECK(Superbird::JsonView::render(ampersands, small_tree).failure == Failure::TooLarge);
        small_tree.build_tree = false;
        CHECK(Superbird::JsonView::render("[" + ampersands + ", 1]", small_tree).rendering.has_value());

        Options no_tree;
        no_tree.build_tree = false;
        auto text_only = Superbird::JsonView::render(R"J({"a": [1, {"b": null}]})J", no_tree);
        CHECK(text_only.rendering.has_value());
        CHECK(text_only.rendering->tree_html.empty());
        CHECK(text_only.rendering->pretty_text == "{\n  \"a\": [\n    1,\n    {\n      \"b\": null\n    }\n  ]\n}\n");
    }

    if (failures != 0) {
        std::fprintf(stderr, "%d JSON view test(s) failed\n", failures);
        return 1;
    }
    std::printf("JSON view tests passed\n");
    return 0;
}
