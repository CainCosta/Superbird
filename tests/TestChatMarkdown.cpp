/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/ChatMarkdown.h>

#include <cstdio>
#include <string>

using Superbird::Ai::chat_markdown_html;
using Superbird::Ai::ChatMarkdownColors;
using Superbird::Ai::settle_streaming;

static int failures = 0;

static void expect_settled(std::string_view markdown, std::string_view expected, int line)
{
    auto actual = settle_streaming(markdown);
    if (actual != expected) {
        std::fprintf(stderr, "FAIL at line %d\n--- streaming ---\n%.*s\n--- expected ---\n%.*s\n--- actual ---\n%s\n", line,
            static_cast<int>(markdown.size()), markdown.data(), static_cast<int>(expected.size()), expected.data(), actual.c_str());
        ++failures;
    }
}

static void expect_html_contains(std::string_view markdown, bool streaming, std::string_view needle, bool present, int line)
{
    auto html = chat_markdown_html(markdown, streaming, ChatMarkdownColors { "#111111", "#222222" });
    if ((html.find(needle) != std::string::npos) != present) {
        std::fprintf(stderr, "FAIL at line %d: expected %s\n  %.*s\nin\n%s\n", line, present ? "to find" : "not to find",
            static_cast<int>(needle.size()), needle.data(), html.c_str());
        ++failures;
    }
}

#define EXPECT_SETTLED(md, out) expect_settled(md, out, __LINE__)
#define EXPECT_HTML(md, streaming, needle) expect_html_contains(md, streaming, needle, true, __LINE__)
#define EXPECT_NO_HTML(md, streaming, needle) expect_html_contains(md, streaming, needle, false, __LINE__)

int main()
{
    // Whole text is left alone.
    EXPECT_SETTLED("Hello **world**.", "Hello **world**.");
    EXPECT_SETTLED("", "");
    EXPECT_SETTLED("a\n\nb\n", "a\n\nb\n");

    // Emphasis still open is closed.
    EXPECT_SETTLED("Hello **wor", "Hello **wor**");
    EXPECT_SETTLED("Hello *wor", "Hello *wor*");
    EXPECT_SETTLED("Hello **wor ", "Hello **wor**");
    EXPECT_SETTLED("Hello **bold*", "Hello **bold**");
    EXPECT_SETTLED("a ~~gone", "a ~~gone~~");
    EXPECT_SETTLED("a _it", "a _it_");
    EXPECT_SETTLED("***both", "***both***");
    EXPECT_SETTLED("**a *b", "**a *b***");
    EXPECT_SETTLED("**bold\nmore", "**bold\nmore**");
    // ...but not across a paragraph or a list item.
    EXPECT_SETTLED("**a**\n\nb", "**a**\n\nb");
    EXPECT_SETTLED("- **a\n- b", "- **a\n- b");
    // Words with underscores and products with stars are not emphasis.
    EXPECT_SETTLED("snake_case and more", "snake_case and more");
    EXPECT_SETTLED("2 * 3 is", "2 * 3 is");
    EXPECT_SETTLED("a\\*b", "a\\*b");

    // A marker with nothing after it yet is left out.
    EXPECT_SETTLED("Here is **", "Here is ");
    EXPECT_SETTLED("Here is `", "Here is ");
    EXPECT_SETTLED("Here is ~~", "Here is ");

    // Code spans.
    EXPECT_SETTLED("run `make", "run `make`");
    EXPECT_SETTLED("run ``a`b", "run ``a`b``");
    EXPECT_SETTLED("x `**`", "x `**`");
    EXPECT_SETTLED("**a `b", "**a `b`**");

    // Links.
    EXPECT_SETTLED("see [the docs](https://exa", "see the docs");
    EXPECT_SETTLED("see ![pic](https://exa", "see pic");
    EXPECT_SETTLED("[a](b\nc\nd", "[a](b\nc\nd");
    EXPECT_SETTLED("[a [b](https://exa", "a b");
    EXPECT_SETTLED("see [the do", "see the do");
    EXPECT_SETTLED("see ![pic", "see pic");
    EXPECT_SETTLED("see [a](b) and c", "see [a](b) and c");

    // Lines that would show their markers wait.
    EXPECT_SETTLED("Para\n-", "Para\n");
    EXPECT_SETTLED("Para\n--", "Para\n");
    EXPECT_SETTLED("Para\n==", "Para\n");
    EXPECT_SETTLED("Para\n``", "Para\n");
    EXPECT_SETTLED("Para\n```py", "Para\n");
    EXPECT_SETTLED("Para\n#", "Para\n");
    EXPECT_SETTLED("Para\n- ", "Para\n");
    EXPECT_SETTLED("Para\n- it", "Para\n- it");
    EXPECT_SETTLED("Para\n## Head", "Para\n## Head");

    // Code blocks: what is inside stays as it is, and a closing fence shows when its line ends.
    EXPECT_SETTLED("```\nlet a = **b", "```\nlet a = **b");
    EXPECT_SETTLED("```\ncode\n``", "```\ncode\n");
    EXPECT_SETTLED("```\ncode\n```\nafter **x", "```\ncode\n```\nafter **x**");
    EXPECT_SETTLED("~~~\n`x\n", "~~~\n`x\n");

    // Tables show once they have their delimiter row, and rows show once they end.
    EXPECT_SETTLED("Intro\n\n| a | b", "Intro\n\n");
    EXPECT_SETTLED("Intro\n\n| a | b |\n", "Intro\n\n");
    EXPECT_SETTLED("Intro\n\n| a | b |\n|--", "Intro\n\n");
    EXPECT_SETTLED("Intro\n\n| a | b |\n|---|---|\n| 1", "Intro\n\n| a | b |\n|---|---|\n");
    EXPECT_SETTLED("| a | b |\n|---|---|\n| 1 | 2 |\n", "| a | b |\n|---|---|\n| 1 | 2 |\n");

    // HTML for the pane.
    EXPECT_HTML("Hello **world**", false, "<strong>world</strong>");
    EXPECT_HTML("Hello **wor", true, "<strong>wor</strong>");
    EXPECT_NO_HTML("Hello **wor", true, "**");
    EXPECT_HTML("use `make`", false, "<code>make</code>");
    EXPECT_HTML("```\nx\n```\n", false, "background-color:#111111;\"><tr><td><pre><code>x</code></pre></td></tr></table>");
    EXPECT_HTML("- [x] done\n", false, "<ul style=\"list-style-type:none;\">");
    EXPECT_HTML("1. [x] done\n", false, "<ol style=\"list-style-type:none;\">");
    EXPECT_HTML("| a |\n|---|\n| 1 |\n", false, "border-style:solid;");
    EXPECT_HTML("| a |\n|---|\n| 1 |\n", false, "border-color:#222222;");
    EXPECT_HTML("- [x] done\n- [ ] not\n", false, "☑ done");
    EXPECT_HTML("- [x] done\n- [ ] not\n", false, "☐ not");
    EXPECT_HTML("~~gone~~", false, "<s>gone</s>");
    EXPECT_HTML("[a](https://x.example)", false, "<a href=\"https://x.example\">a</a>");
    // Raw HTML and images from the agent stay text and links.
    EXPECT_NO_HTML("<img src=x onerror=y>", false, "<img");
    EXPECT_HTML("<b>hi</b>", false, "&lt;b&gt;hi&lt;/b&gt;");
    EXPECT_NO_HTML("<div>\nblock\n</div>\n", false, "<div>");
    EXPECT_HTML("![alt](file:///etc/x.png)", false, "<a href=\"file:///etc/x.png\">alt</a>");
    EXPECT_NO_HTML("![alt](file:///etc/x.png)", false, "<img");
    // No front matter in chat: a rule at the top stays a rule.
    EXPECT_NO_HTML("---\na: b\n---\n", false, "front-matter");

    // Every prefix of a long answer settles without trouble.
    {
        std::string answer = "# Plan\n\nHere is **the plan** with `code` and a [link](https://example.com).\n\n"
                             "1. First *step*\n2. Second ~~step~~\n\n```js\nconst a = '**';\n```\n\n"
                             "| a | b |\n|---|---|\n| 1 | 2 |\n\n> quoted _text_\n\n- [ ] task\n";
        for (size_t i = 0; i <= answer.size(); ++i)
            (void)chat_markdown_html(std::string_view(answer).substr(0, i), true, ChatMarkdownColors { "#111111", "#222222" });
    }

    if (failures != 0) {
        std::fprintf(stderr, "%d chat Markdown test(s) failed\n", failures);
        return 1;
    }
    std::printf("Chat Markdown tests passed\n");
    return 0;
}
