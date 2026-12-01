/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <LibWeb/Superbird/Markdown.h>

#include <cstdio>
#include <cstdlib>
#include <string>

using Superbird::Markdown::to_html;

static int failures = 0;

static void expect_html(std::string_view markdown, std::string_view expected, int line)
{
    auto actual = to_html(markdown);
    if (actual != expected) {
        std::fprintf(stderr, "FAIL at line %d\n--- markdown ---\n%.*s\n--- expected ---\n%.*s--- actual ---\n%s\n", line,
            static_cast<int>(markdown.size()), markdown.data(), static_cast<int>(expected.size()), expected.data(), actual.c_str());
        ++failures;
    }
}

static void expect_contains(std::string_view markdown, std::string_view needle, int line)
{
    auto actual = to_html(markdown);
    if (actual.find(needle) == std::string::npos) {
        std::fprintf(stderr, "FAIL at line %d: expected to find\n  %.*s\nin\n%s\n", line, static_cast<int>(needle.size()), needle.data(), actual.c_str());
        ++failures;
    }
}

#define EXPECT_HTML(md, html) expect_html(md, html, __LINE__)
#define EXPECT_CONTAINS(md, needle) expect_contains(md, needle, __LINE__)

int main()
{
    // Headings, with GitHub-style ids.
    EXPECT_HTML("# Hello world\n", "<h1 id=\"hello-world\">Hello world</h1>\n");
    EXPECT_HTML("## Install & run ##\n", "<h2 id=\"install--run\">Install &amp; run</h2>\n");
    EXPECT_HTML("Title\n=====\n", "<h1 id=\"title\">Title</h1>\n");
    EXPECT_HTML("Sub\n---\n", "<h2 id=\"sub\">Sub</h2>\n");
    EXPECT_HTML("# A\n# A\n", "<h1 id=\"a\">A</h1>\n<h1 id=\"a-1\">A</h1>\n");
    EXPECT_HTML("#NoSpace\n", "<p>#NoSpace</p>\n");

    // Paragraphs and line breaks.
    EXPECT_HTML("one\ntwo\n\nthree\n", "<p>one\ntwo</p>\n<p>three</p>\n");
    EXPECT_HTML("hard  \nbreak\n", "<p>hard<br />\nbreak</p>\n");

    // Emphasis, strong, strikethrough and code.
    EXPECT_HTML("*a* **b** ***c*** _d_ __e__ ~~f~~\n", "<p><em>a</em> <strong>b</strong> <em><strong>c</strong></em> <em>d</em> <strong>e</strong> <del>f</del></p>\n");
    EXPECT_HTML("snake_case_name\n", "<p>snake_case_name</p>\n");
    EXPECT_HTML("`a < b` and ``x ` y``\n", "<p><code>a &lt; b</code> and <code>x ` y</code></p>\n");
    EXPECT_HTML("2 * 3 * 4\n", "<p>2 * 3 * 4</p>\n");
    EXPECT_HTML("\\*not em\\*\n", "<p>*not em*</p>\n");

    // Links and images.
    EXPECT_HTML("[Ladybird](https://ladybird.org \"Site\")\n", "<p><a href=\"https://ladybird.org\" title=\"Site\">Ladybird</a></p>\n");
    EXPECT_HTML("![logo](img/logo.png)\n", "<p><img src=\"img/logo.png\" alt=\"logo\" /></p>\n");
    EXPECT_HTML("[**bold** link](a.md)\n", "<p><a href=\"a.md\"><strong>bold</strong> link</a></p>\n");
    EXPECT_HTML("[ref] and [text][ref]\n\n[ref]: https://example.com\n", "<p><a href=\"https://example.com\">ref</a> and <a href=\"https://example.com\">text</a></p>\n");
    EXPECT_HTML("[![badge](b.svg)](https://ci)\n", "<p><a href=\"https://ci\"><img src=\"b.svg\" alt=\"badge\" /></a></p>\n");
    EXPECT_HTML("see https://example.com/a_b. ok\n", "<p>see <a href=\"https://example.com/a_b\">https://example.com/a_b</a>. ok</p>\n");
    EXPECT_HTML("<https://x.org> <me@x.org>\n", "<p><a href=\"https://x.org\">https://x.org</a> <a href=\"mailto:me@x.org\">me@x.org</a></p>\n");
    EXPECT_HTML("[not a link]\n", "<p>[not a link]</p>\n");
    EXPECT_HTML("[a](<my file.md>)\n", "<p><a href=\"my%20file.md\">a</a></p>\n");
    EXPECT_HTML("(see www.example.com)\n", "<p>(see <a href=\"http://www.example.com\">www.example.com</a>)</p>\n");

    // Escaping.
    EXPECT_HTML("a < b & c > d \"q\"\n", "<p>a &lt; b &amp; c &gt; d &quot;q&quot;</p>\n");
    EXPECT_HTML("&copy; &#169;\n", "<p>&copy; &#169;</p>\n");

    // Code blocks.
    EXPECT_HTML("```js\nlet a = 1 < 2;\n```\n", "<pre><code class=\"language-js\">let a = 1 &lt; 2;\n</code></pre>\n");
    EXPECT_HTML("~~~\nunclosed\n", "<pre><code>unclosed\n</code></pre>\n");
    EXPECT_HTML("    indented\n    code\n", "<pre><code>indented\ncode\n</code></pre>\n");

    // Block quotes.
    EXPECT_HTML("> quote\nlazy\n> # Head\n", "<blockquote>\n<p>quote\nlazy</p>\n<h1 id=\"head\">Head</h1>\n</blockquote>\n");

    // Lists.
    EXPECT_HTML("- a\n- b\n", "<ul>\n<li>a</li>\n<li>b</li>\n</ul>\n");
    EXPECT_HTML("- a\n\n- b\n", "<ul>\n<li>\n<p>a</p>\n</li>\n<li>\n<p>b</p>\n</li>\n</ul>\n");
    EXPECT_HTML("3. c\n4. d\n", "<ol start=\"3\">\n<li>c</li>\n<li>d</li>\n</ol>\n");
    EXPECT_HTML("- a\n  - b\n- c\n", "<ul>\n<li>a\n<ul>\n<li>b</li>\n</ul></li>\n<li>c</li>\n</ul>\n");
    EXPECT_HTML("- [ ] todo\n- [x] done\n", "<ul class=\"contains-task-list\">\n<li class=\"task-list-item\"><input type=\"checkbox\" disabled=\"\" /> todo</li>\n<li class=\"task-list-item\"><input type=\"checkbox\" disabled=\"\" checked=\"\" /> done</li>\n</ul>\n");
    EXPECT_HTML("- a\n+ b\n", "<ul>\n<li>a</li>\n</ul>\n<ul>\n<li>b</li>\n</ul>\n");
    EXPECT_HTML("* * *\n", "<hr />\n");
    EXPECT_HTML("1. one\n   ```\n   code\n   ```\n2. two\n", "<ol>\n<li>one\n<pre><code>code\n</code></pre></li>\n<li>two</li>\n</ol>\n");
    EXPECT_HTML("text\n- item\n", "<p>text</p>\n<ul>\n<li>item</li>\n</ul>\n");
    EXPECT_HTML("The year\n1999. was\n", "<p>The year\n1999. was</p>\n");

    // Tables.
    EXPECT_HTML("| a | b |\n|:--|--:|\n| 1 | `x\\|y` |\n", "<table>\n<thead>\n<tr><th align=\"left\">a</th><th align=\"right\">b</th></tr>\n</thead>\n<tbody>\n<tr><td align=\"left\">1</td><td align=\"right\"><code>x|y</code></td></tr>\n</tbody>\n</table>\n");
    EXPECT_CONTAINS("a | b\n--- | ---\n1 | 2\n3\n", "<tr><td>3</td><td></td></tr>");

    // Raw HTML passes through for the sanitizer to judge.
    EXPECT_HTML("<div align=\"center\">\n<img src=\"x.png\">\n</div>\n", "<div align=\"center\">\n<img src=\"x.png\">\n</div>\n");
    EXPECT_HTML("a <kbd>Ctrl</kbd> b\n", "<p>a <kbd>Ctrl</kbd> b</p>\n");

    // Front matter and thematic breaks.
    EXPECT_HTML("---\ntitle: x\n---\n# H\n", "<pre class=\"front-matter\"><code>title: x\n</code></pre>\n<h1 id=\"h\">H</h1>\n");
    EXPECT_HTML("a\n\n---\n\nb\n", "<p>a</p>\n<hr />\n<p>b</p>\n");

    // Line endings, tabs and empty input.
    EXPECT_HTML("a\r\nb\r\n", "<p>a\nb</p>\n");
    EXPECT_HTML("", "");
    EXPECT_HTML("\xEF\xBB\xBF# BOM\n", "<h1 id=\"bom\">BOM</h1>\n");

    // Review fixes: blocks right after reference definitions, nested loose lists, repeated ids.
    EXPECT_HTML("[ref]: https://x\n# Heading\n", "<h1 id=\"heading\">Heading</h1>\n");
    EXPECT_HTML("- a\n  - b\n\n  - c\n- d\n", "<ul>\n<li>a\n<ul>\n<li>\n<p>b</p>\n</li>\n<li>\n<p>c</p>\n</li>\n</ul></li>\n<li>d</li>\n</ul>\n");
    EXPECT_HTML("# A\n# A\n# A-1\n", "<h1 id=\"a\">A</h1>\n<h1 id=\"a-1\">A</h1>\n<h1 id=\"a-1-1\">A-1</h1>\n");
    EXPECT_HTML("# !!\n# ++\n", "<h1>!!</h1>\n<h1>++</h1>\n");

    // Link reference definitions only count where a paragraph could start, in any container.
    EXPECT_HTML("[x]\n\n    [x]: https://evil\n", "<p>[x]</p>\n<pre><code>[x]: https://evil\n</code></pre>\n");
    EXPECT_HTML("[x]\n\n```\n[x]: https://evil\n```\n", "<p>[x]</p>\n<pre><code>[x]: https://evil\n</code></pre>\n");
    EXPECT_HTML("text\n[x]: https://evil\n\n[x]\n", "<p>text\n[x]: <a href=\"https://evil\">https://evil</a></p>\n<p>[x]</p>\n");
    EXPECT_HTML("[x]\n\n> [x]: https://q\n", "<p><a href=\"https://q\">x</a></p>\n<blockquote>\n</blockquote>\n");
    EXPECT_HTML("- [x]: https://l\n\n[x]\n", "<ul>\n<li></li>\n</ul>\n<p><a href=\"https://l\">x</a></p>\n");
    EXPECT_HTML("[x]: https://first\n[x]: https://second\n\n[x]\n", "<p><a href=\"https://first\">x</a></p>\n");

    // Deep nesting must not blow the stack.
    {
        std::string deep(5000, '>');
        deep += " x\n";
        auto html = to_html(deep);
        if (html.empty()) {
            std::fprintf(stderr, "FAIL: deep nesting rendered nothing\n");
            ++failures;
        }
        std::string brackets(20000, '[');
        (void)to_html(brackets);
        std::string stars;
        for (int i = 0; i < 5000; ++i)
            stars += "*a ";
        (void)to_html(stars);
    }

    if (failures != 0) {
        std::fprintf(stderr, "%d Markdown test(s) failed\n", failures);
        return 1;
    }
    std::printf("Markdown tests passed\n");
    return 0;
}
