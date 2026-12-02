/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// Intent (approved plan for per-site themes and scripts): items keep their last 20 versions and who made them; a
// private window never runs scripts and runs themes only when the person turns that on; a file Superbird would not run
// is refused with a reason.

#include <UI/Qt/Superbird/Modules/SiteCustomizations/SiteCustomizationsModel.h>

#include <cstdio>
#include <regex>
#include <string>

using namespace Superbird::SiteCustomizations;
using Web::Superbird::SiteCustomization::entries_from_json;

static int failures = 0;

static void check(bool condition, char const* what, int line)
{
    if (!condition) {
        std::fprintf(stderr, "FAIL at line %d: %s\n", line, what);
        ++failures;
    }
}

#define CHECK(cond) check(cond, #cond, __LINE__)

static std::string theme(std::string const& name, std::string const& css, std::string const& domain = "example.com")
{
    return "/* ==UserStyle==\n@name " + name + "\n@namespace test\n==/UserStyle== */\n@-moz-document domain(\"" + domain + "\") { " + css + " }\n";
}

static std::string script(std::string const& name, std::string const& match = "https://*.example.com/*")
{
    return "// ==UserScript==\n// @name " + name + "\n// @namespace test\n// @match " + match + "\n// ==/UserScript==\nconsole.log(1);\n";
}

static bool std_regex_matcher(std::string_view pattern, bool ignore_case, std::string_view text)
{
    try {
        std::regex expression { std::string { pattern }, ignore_case ? std::regex::ECMAScript | std::regex::icase : std::regex::ECMAScript };
        return std::regex_search(std::string { text }, expression);
    } catch (std::regex_error const&) {
        return false;
    }
}

int main()
{
    Web::Superbird::SiteCustomization::set_regex_matcher(std_regex_matcher);

    // A new theme and script are kept, enabled, with who made them.
    {
        Model model;
        auto added = model.add_or_replace(Kind::Theme, theme("Dark", "body { color: red }"), "ai:Claude Code", 1000);
        CHECK(added.ok() && added.id == 1);
        auto kept = model.add_or_replace(Kind::Script, script("Hide"), MADE_BY_PERSON, 2000);
        CHECK(kept.ok() && kept.id == 2);
        CHECK(model.find(1)->made_by == "ai:Claude Code");
        CHECK(model.find(1)->enabled);
        CHECK(model.find(2)->kind == Kind::Script);
    }

    // The same name and namespace is the same item: a second install is a new version, not a second item.
    {
        Model model;
        model.add_or_replace(Kind::Theme, theme("Dark", "a { color: red }"), "you", 1);
        auto again = model.add_or_replace(Kind::Theme, theme("Dark", "a { color: blue }"), "ai:Codex", 2);
        CHECK(again.ok() && again.id == 1);
        CHECK(model.items().size() == 1);
        CHECK(model.find(1)->versions.size() == 1);
        CHECK(model.find(1)->versions[0].made_by == "you");
        CHECK(model.find(1)->made_by == "ai:Codex");
    }

    // Only the last 20 versions are kept, newest first, and one can be restored.
    {
        Model model;
        model.add_or_replace(Kind::Theme, theme("Dark", "a { margin: 0px }"), "you", 1);
        for (int n = 1; n <= 25; ++n)
            CHECK(model.update(1, theme("Dark", "a { margin: " + std::to_string(n) + "px }"), "you", 1 + n).ok());
        auto const& item = *model.find(1);
        CHECK(item.versions.size() == MAXIMUM_VERSIONS);
        CHECK(item.versions.front().source.find("margin: 24px") != std::string::npos);
        CHECK(item.versions.back().source.find("margin: 5px") != std::string::npos);
        auto oldest_kept = item.versions.back().id;
        CHECK(model.restore(1, oldest_kept, "you", 99).ok());
        CHECK(model.find(1)->source.find("margin: 5px") != std::string::npos);
        CHECK(!model.restore(1, 123456, "you", 100).ok());
        // Saving what is already there adds no version.
        auto count = model.find(1)->versions.size();
        CHECK(model.update(1, model.find(1)->source, "you", 101).ok());
        CHECK(model.find(1)->versions.size() == count);
    }

    // What Superbird will not run is refused, and changes nothing.
    {
        Model model;
        auto bad = model.add_or_replace(Kind::Script, "// ==UserScript==\n// @name X\n// @match https://a.test/*\n// @grant GM_xmlhttpRequest\n// ==/UserScript==\n", "you", 1);
        CHECK(!bad.ok() && bad.error.find("GM_xmlhttpRequest") != std::string::npos);
        auto wrong = model.add_or_replace(Kind::Theme, script("Hide"), "you", 1);
        CHECK(!wrong.ok() && wrong.error.find("user script") != std::string::npos);
        CHECK(model.items().empty());
        model.add_or_replace(Kind::Theme, theme("Dark", "a { color: red }"), "you", 1);
        CHECK(!model.update(1, "body { color: red }", "you", 2).ok());
        CHECK(model.find(1)->versions.empty());
    }

    // What each kind of window is told.
    {
        Model model;
        model.add_or_replace(Kind::Theme, theme("Dark", "body { color: red }"), "you", 1);
        model.add_or_replace(Kind::Script, script("Hide"), "you", 1);
        auto normal = model.entries(Audience::Normal, false);
        CHECK(normal.size() == 2);
        CHECK(normal[0].content.find("color: red !important") != std::string::npos);
        CHECK(model.entries(Audience::Private, false).empty());
        auto private_with_themes = model.entries(Audience::Private, true);
        CHECK(private_with_themes.size() == 1 && private_with_themes[0].kind == Kind::Theme);
        // A switched-off item is told to nobody.
        model.set_enabled(1, false);
        CHECK(model.entries(Audience::Normal, false).size() == 1);
        CHECK(model.entries(Audience::Private, true).empty());
        auto json = model.entries_json(Audience::Normal, false);
        auto back = entries_from_json(json);
        CHECK(back.has_value() && back->size() == 1 && (*back)[0].kind == Kind::Script);
    }

    // Which items run on a page, for the button in the address bar.
    {
        Model model;
        model.add_or_replace(Kind::Theme, theme("Dark", "body { color: red }", "example.com"), "you", 1);
        model.add_or_replace(Kind::Script, script("Hide", "https://shop.test/*"), "you", 1);
        CHECK(model.active_for("https://www.example.com/a", Audience::Normal, false).size() == 1);
        CHECK(model.active_for("https://shop.test/x", Audience::Normal, false).size() == 1);
        CHECK(model.active_for("https://other.test/", Audience::Normal, false).empty());
        CHECK(model.active_for("file:///tmp/a.html", Audience::Normal, false).empty());
        CHECK(model.active_for("https://shop.test/x", Audience::Private, true).empty());
        CHECK(model.active_for("https://www.example.com/a", Audience::Private, true).size() == 1);

        // The toolbar's popup lists what was written for a site whether it is on or off, so it can be switched back on.
        model.set_enabled(1, false);
        CHECK(model.active_for("https://www.example.com/a", Audience::Normal, false).empty());
        auto written = model.written_for("https://www.example.com/a");
        CHECK(written.size() == 1 && written[0]->id == 1 && !written[0]->enabled);
        CHECK(model.written_for("https://other.test/").empty());
    }

    // A library fetched when a script was installed goes into what the script runs.
    {
        Model model;
        std::string source = "// ==UserScript==\n// @name Lib\n// @match https://a.test/*\n// @require https://cdn.test/lib.js\n// ==/UserScript==\nuse();\n";
        model.add_or_replace(Kind::Script, source, "you", 1);
        model.set_libraries(1, { { "https://cdn.test/lib.js", "var LIB_BODY = 1;" } });
        auto entries = model.entries(Audience::Normal, false);
        CHECK(entries.size() == 1);
        CHECK(entries[0].content.find("var LIB_BODY = 1;") != std::string::npos);
        CHECK(entries[0].content.find("use();") > entries[0].content.find("var LIB_BODY"));
    }

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("TestSiteCustomizationsModel: ok\n");
    return 0;
}
