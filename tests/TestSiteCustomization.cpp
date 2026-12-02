/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

// Intent: per-site themes (UserCSS, Stylus' format) and user scripts (==UserScript==) install as they are, apply only
// to the sites they name, and a theme wins ties without !important (approved plan for per-site themes and scripts).

#include <LibWeb/Superbird/SiteCustomization.h>

#include <cstdio>
#include <regex>
#include <string>

using namespace Web::Superbird::SiteCustomization;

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

// The shape of a style from userstyles.world: a header with variables, then plain CSS inside @-moz-document.
static constexpr char const* DARK_STYLE = R"CSS(/* ==UserStyle==
@name         Dark Example
@namespace    github.com/example/dark
@version      1.2.0
@description  Dark mode for example sites
@author       Someone
@license      MIT
@preprocessor default
@var color accent "Accent" #ff8800
@var text family "Font" "Fira Sans"
@var checkbox round "Round corners" 1
@var number size "Size" [16, 10, 30, 1, "px"]
==/UserStyle== */
@-moz-document domain("example.com"), url-prefix("https://docs.example.org/guide") {
    body { background: #111; color: /*[[accent]]*/; font-family: /*[[family]]*/; font-size: /*[[size]]*/ }
    a:hover { text-decoration: none; border-radius: /*[[round]]*/px }
}
@-moz-document regexp("https://blog\\.example\\.net/\\d+/.*") {
    article { max-width: 60ch }
}
)CSS";

// What Greasy Fork serves: a header, then code.
static constexpr char const* SCRIPT = R"JS(// ==UserScript==
// @name         Hide Banner
// @namespace    https://greasyfork.org/users/1
// @version      0.3
// @description  Hides the cookie banner
// @match        https://*.example.com/*
// @include      /^https:\/\/shop\.example\.org\/item\/\d+$/
// @exclude      https://www.example.com/private/*
// @run-at       document-start
// @noframes
// @require      https://cdn.example.com/lib.min.js
// @grant        GM_addStyle
// @grant        GM_info
// ==/UserScript==

GM_addStyle('.banner { display: none }');
)JS";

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
    set_regex_matcher(std_regex_matcher);

    // A UserCSS file is read as it is, variables at their defaults.
    {
        auto parsed = parse_user_css(DARK_STYLE);
        CHECK(parsed.error.empty());
        CHECK(parsed.name == "Dark Example");
        CHECK(parsed.version == "1.2.0");
        CHECK(parsed.author == "Someone");
        CHECK(parsed.sections.size() == 2);
        CHECK(has(parsed.sections[0].css, "color: #ff8800;"));
        CHECK(has(parsed.sections[0].css, "font-family: Fira Sans;"));
        CHECK(has(parsed.sections[0].css, "font-size: 16px "));
        CHECK(has(parsed.sections[0].css, "border-radius: 1px"));
        CHECK(parsed.sections[0].patterns.size() == 2);
        CHECK(parsed.sections[0].patterns[0].kind == PatternKind::Domain);
        CHECK(parsed.sections[1].patterns[0].kind == PatternKind::RegexpAnchored);
        CHECK(parsed.sections[1].patterns[0].value == "https://blog\\.example\\.net/\\d+/.*");
    }

    // The four @-moz-document conditions.
    {
        auto parsed = parse_user_css(DARK_STYLE);
        auto const& patterns = parsed.sections[0].patterns;
        CHECK(applies({ patterns[0] }, {}, "https://example.com/"));
        CHECK(applies({ patterns[0] }, {}, "https://news.example.com/a?b=1#c"));
        CHECK(!applies({ patterns[0] }, {}, "https://notexample.com/"));
        CHECK(!applies({ patterns[0] }, {}, "https://example.com.evil.net/"));
        CHECK(applies({ patterns[1] }, {}, "https://docs.example.org/guide/intro"));
        CHECK(!applies({ patterns[1] }, {}, "https://docs.example.org/other"));
        CHECK(matches({ PatternKind::Url, "https://a.test/x" }, "https://a.test/x#frag"));
        CHECK(!matches({ PatternKind::Url, "https://a.test/x" }, "https://a.test/x/y"));
        CHECK(applies({ parsed.sections[1].patterns[0] }, {}, "https://blog.example.net/2024/post"));
        CHECK(!applies({ parsed.sections[1].patterns[0] }, {}, "https://blog.example.net/about"));
    }

    // CSS outside any @-moz-document applies everywhere; a file with neither is empty.
    {
        auto parsed = parse_user_css("/* ==UserStyle==\n@name Plain\n==/UserStyle== */\nbody { color: red }\n@-moz-document domain(\"a.test\") { p { margin: 0 } }\n");
        CHECK(parsed.error.empty());
        CHECK(parsed.sections.size() == 2);
        CHECK(parsed.sections[0].patterns[0].kind == PatternKind::All);
        CHECK(has(parsed.sections[0].css, "body { color: red }"));
        CHECK(!has(parsed.sections[0].css, "margin"));
    }

    // What Superbird will not run is refused with a reason.
    {
        auto less = parse_user_css("/* ==UserStyle==\n@name L\n@preprocessor less\n==/UserStyle== */\n");
        CHECK(has(less.error, "less"));
        auto select = parse_user_css("/* ==UserStyle==\n@name S\n@var select pick \"Pick\" {\n==/UserStyle== */\n");
        CHECK(has(select.error, "select"));
        auto none = parse_user_css("body { color: red }");
        CHECK(has(none.error, "==UserStyle=="));
        auto nameless = parse_user_css("/* ==UserStyle==\n@version 1\n==/UserStyle== */\n");
        CHECK(has(nameless.error, "@name"));
    }

    // A user script header.
    {
        auto parsed = parse_user_script(SCRIPT);
        CHECK(parsed.error.empty());
        CHECK(parsed.name == "Hide Banner");
        CHECK(parsed.run_at == RunAt::Start);
        CHECK(parsed.no_frames);
        CHECK(parsed.includes.size() == 2);
        CHECK(parsed.includes[0].kind == PatternKind::Match);
        CHECK(parsed.includes[1].kind == PatternKind::Regex);
        CHECK(parsed.excludes.size() == 1);
        CHECK(parsed.requires_.size() == 1 && parsed.requires_[0] == "https://cdn.example.com/lib.min.js");
        CHECK(has(parsed.script_body, "GM_addStyle('.banner"));
        CHECK(!has(parsed.script_body, "==UserScript=="));

        CHECK(applies(parsed.includes, parsed.excludes, "https://www.example.com/page"));
        CHECK(applies(parsed.includes, parsed.excludes, "https://example.com/"));
        CHECK(!applies(parsed.includes, parsed.excludes, "https://www.example.com/private/a"));
        CHECK(applies(parsed.includes, parsed.excludes, "https://shop.example.org/item/42"));
        CHECK(!applies(parsed.includes, parsed.excludes, "https://shop.example.org/item/abc"));
        // A pattern that does not compile matches nothing rather than everything.
        CHECK(!matches({ PatternKind::Regex, "/(/" }, "https://example.com/"));
        // Scripts and themes only ever apply to web pages.
        CHECK(!applies({ { PatternKind::All, {} } }, {}, "file:///etc/hosts"));
        CHECK(!applies({ { PatternKind::All, {} } }, {}, "about:settings"));
        CHECK(!applies({ { PatternKind::All, {} } }, {}, "view-source:https://example.com/"));
        CHECK(applies({ { PatternKind::Match, "<all_urls>" } }, {}, "http://localhost:8080/x"));
        // A @match may name a port; without one it matches any port, and the scheme's own port is the same as none.
        CHECK(matches({ PatternKind::Match, "http://localhost:8080/*" }, "http://localhost:8080/x"));
        CHECK(!matches({ PatternKind::Match, "http://localhost:8080/*" }, "http://localhost:9090/x"));
        CHECK(!matches({ PatternKind::Match, "http://localhost:8080/*" }, "http://localhost/x"));
        CHECK(matches({ PatternKind::Match, "http://localhost/*" }, "http://localhost:8080/x"));
        CHECK(matches({ PatternKind::Match, "http://localhost:*/*" }, "http://localhost:3000/x"));
        CHECK(matches({ PatternKind::Match, "https://example.com:443/*" }, "https://example.com/x"));
        CHECK(matches({ PatternKind::Match, "https://[::1]:8443/*" }, "https://[::1]:8443/x"));
        CHECK(matches({ PatternKind::Match, "*://example.com:443/*" }, "https://example.com/x"));
        CHECK(!matches({ PatternKind::Match, "*://example.com:443/*" }, "http://example.com/x"));
        CHECK(matches({ PatternKind::Match, "*://example.com:0443/*" }, "https://example.com/x"));
        CHECK(!matches({ PatternKind::Match, "http://h:8080foo/*" }, "http://h:8080/x"));
        // So an exclude with a port holds.
        CHECK(!applies({ { PatternKind::All, {} } }, { { PatternKind::Match, "http://localhost:8080/admin/*" } }, "http://localhost:8080/admin/x"));
        // An @include or @exclude regular expression is found anywhere in the address, as in Tampermonkey, so an
        // exclude written without anchors excludes.
        CHECK(matches({ PatternKind::Regex, "/private/" }, "https://example.com/private/a"));
        CHECK(!applies({ { PatternKind::All, {} } }, { { PatternKind::Regex, "/\\/admin\\//" } }, "https://example.com/admin/users"));
        CHECK(!matches({ PatternKind::RegexpAnchored, "private" }, "https://example.com/private/a"));
        CHECK(!applies({ { PatternKind::Match, "http://*/*" } }, {}, "https://example.com/"));
        CHECK(applies({ { PatternKind::Glob, "https://example.com/*/edit" } }, {}, "https://example.com/a/b/edit"));
    }

    // Powers Superbird does not give a script are refused, naming the one that was asked for.
    {
        auto parsed = parse_user_script("// ==UserScript==\n// @name X\n// @match https://a.test/*\n// @grant GM_xmlhttpRequest\n// ==/UserScript==\nfoo();\n");
        CHECK(has(parsed.error, "GM_xmlhttpRequest"));
        auto resource = parse_user_script("// ==UserScript==\n// @name X\n// @match https://a.test/*\n// @resource css https://a.test/x.css\n// ==/UserScript==\n");
        CHECK(has(resource.error, "@resource"));
        auto granted_none = parse_user_script("// ==UserScript==\n// @name X\n// @match https://a.test/*\n// @grant none\n// ==/UserScript==\n");
        CHECK(granted_none.error.empty());
        auto no_site = parse_user_script("// ==UserScript==\n// @name X\n// ==/UserScript==\n");
        CHECK(has(no_site.error, "@match"));
        auto no_header = parse_user_script("alert(1)");
        CHECK(has(no_header.error, "==UserScript=="));
    }

    // What file a page is.
    {
        CHECK(kind_of_source(SCRIPT) == Kind::Script);
        CHECK(kind_of_source(DARK_STYLE) == Kind::Theme);
        CHECK(!kind_of_source("console.log(1)").has_value());
    }

    // A theme wins ties by having every declaration important, except where !important would void the rule.
    {
        auto forced = force_important("body { color: red; background: url(data:image/png;base64,AAA) }\n"
                                      "@media (min-width: 1px) { a { margin: 0 !important; padding: 0 } }\n"
                                      "@keyframes spin { from { opacity: 0 } to { opacity: 1 } }\n"
                                      "@font-face { font-family: X; src: url(x.woff) }\n"
                                      "p { color: blue; & span { color: red } }\n");
        CHECK(has(forced, "color: red !important;"));
        CHECK(has(forced, "background: url(data:image/png;base64,AAA) !important"));
        CHECK(has(forced, "margin: 0 !important;"));
        CHECK(!has(forced, "!important !important"));
        // "! important" with a space is already important, so nothing is added that would void it.
        CHECK(force_important("a { color: red ! important }") == "a { color: red ! important }");
        CHECK(has(forced, "padding: 0 !important"));
        CHECK(has(forced, "from { opacity: 0 } to { opacity: 1 }"));
        CHECK(has(forced, "font-family: X; src: url(x.woff) }"));
        CHECK(has(forced, "color: blue !important;"));
        CHECK(has(forced, "& span {"));
        CHECK(has(forced, "color: red !important"));
        // A string or comment holding braces or semicolons does not end a declaration.
        auto tricky = force_important("a::before { content: \"};{\"; /* x; y */ color: red }");
        CHECK(has(tricky, "content: \"};{\" !important;"));
        CHECK(has(tricky, "color: red !important}"));
    }

    // A script runs inside a function of its own, with GM_info and GM_addStyle, at the moment it asked for.
    {
        auto parsed = parse_user_script(SCRIPT);
        auto code = compose_script(parsed, { "var lib = 1;" });
        CHECK(has(code, "\"name\":\"Hide Banner\""));
        CHECK(has(code, "function GM_addStyle"));
        CHECK(has(code, "var lib = 1;"));
        CHECK(has(code, "GM_addStyle('.banner"));
        CHECK(has(code, "run();\n})();"));
        parsed.run_at = RunAt::Idle;
        CHECK(has(compose_script(parsed, {}), "addEventListener(\"load\""));
        parsed.run_at = RunAt::Ready;
        CHECK(has(compose_script(parsed, {}), "DOMContentLoaded\", run"));
        // A final line comment in the script cannot swallow the end of the wrapper.
        parsed.script_body = "foo(); // done";
        CHECK(has(compose_script(parsed, {}), "// done\n} catch"));
    }

    // What the browser hands the web content process comes back the same, text with quotes and line separators included.
    {
        Entry theme { .id = 7, .kind = Kind::Theme, .includes = { { PatternKind::Domain, "example.com" } }, .excludes = {}, .no_frames = false, .content = "a::before { content: \"\\\"\xE2\x80\xA8\" }\n" };
        Entry script { .id = 9, .kind = Kind::Script, .includes = { { PatternKind::Match, "*://*/*" } }, .excludes = { { PatternKind::Glob, "*/x" } }, .no_frames = true, .content = "run();" };
        auto json = entries_to_json({ theme, script });
        auto back = entries_from_json(json);
        CHECK(back.has_value() && back->size() == 2);
        if (back && back->size() == 2) {
            CHECK((*back)[0].id == 7 && (*back)[0].kind == Kind::Theme);
            CHECK((*back)[0].content == theme.content);
            CHECK((*back)[0].includes[0].kind == PatternKind::Domain && (*back)[0].includes[0].value == "example.com");
            CHECK((*back)[1].no_frames && (*back)[1].excludes.size() == 1);
        }
        CHECK(!entries_from_json("{").has_value());
        CHECK(!entries_from_json("[{\"id\":1}]").has_value());
        CHECK(entries_from_json("[]").has_value());
    }

    // Characterization: a '?' is a wildcard in an @include glob but a literal in a match pattern; stars match any run.
    {
        CHECK(matches({ PatternKind::Glob, "https://example.com/a?c" }, "https://example.com/abc"));
        CHECK(!matches({ PatternKind::Glob, "https://example.com/a?c" }, "https://example.com/ac"));
        CHECK(matches({ PatternKind::Glob, "HTTPS://EXAMPLE.com/*" }, "https://example.com/x"));
        CHECK(matches({ PatternKind::Glob, "*" }, "https://example.com/"));
        // A '*' in a glob stays a wildcard even where the address has a '*', as a match pattern's does.
        CHECK(matches({ PatternKind::Glob, "https://a.test/*b" }, "https://a.test/*xb"));
        CHECK(matches({ PatternKind::Glob, "https://a.test/x*b" }, "https://a.test/x*xb"));
        CHECK(!matches({ PatternKind::Glob, "https://a.test/*b" }, "https://a.test/*x"));
        CHECK(matches({ PatternKind::Glob, "https://a.test/*b" }, "https://a.test/axb"));
        CHECK(matches({ PatternKind::Match, "https://a.test/*b" }, "https://a.test/*xb"));
        CHECK(!matches({ PatternKind::Match, "https://example.com/a?c" }, "https://example.com/abc"));
        CHECK(matches({ PatternKind::Match, "https://example.com/a?c" }, "https://example.com/a?c"));
        CHECK(matches({ PatternKind::Match, "https://example.com/*b*" }, "https://example.com/aabba"));
        CHECK(!matches({ PatternKind::Match, "https://example.com/*b" }, "https://example.com/aabba"));
        CHECK(matches({ PatternKind::Match, "https://*.example.com/**" }, "https://example.com/"));
        CHECK(matches({ PatternKind::UrlPrefix, "https://example.com/a" }, "https://example.com/ab#x"));
        CHECK(!matches({ PatternKind::UrlPrefix, "https://example.com/a" }, "https://example.org/a"));
        CHECK(matches({ PatternKind::Domain, "Example.COM" }, "https://www.example.com/"));
        CHECK(matches({ PatternKind::Regex, "/EXAMPLE/i" }, "https://example.com/"));
        CHECK(!matches({ PatternKind::Regex, "/EXAMPLE/" }, "https://example.com/"));
    }

    // Characterization: the first unsupported @grant or @resource names the problem; later ones do not replace it.
    {
        auto header = [](std::string lines) { return "// ==UserScript==\n// @name N\n// @match https://a.test/*\n" + lines + "// ==/UserScript==\nx();\n"; };
        CHECK(parse_user_script(header("// @grant GM_setValue\n// @grant GM_getValue\n")).error == "It needs GM_setValue, which Superbird scripts do not get. Scripts here run as part of the page and can use only GM_addStyle and GM_info.");
        CHECK(parse_user_script(header("// @grant GM_setValue\n// @resource r https://a.test/r\n")).error.find("GM_setValue") != std::string::npos);
        CHECK(parse_user_script(header("// @resource r https://a.test/r\n// @grant GM_setValue\n")).error == "It uses @resource, which Superbird scripts do not get.");
        CHECK(parse_user_script(header("// @run-at later\n// @grant GM_setValue\n")).error.find("\"later\"") != std::string::npos);
        CHECK(parse_user_script(header("// @grant none\n// @grant unsafeWindow\n// @grant GM_info\n")).error.empty());
        CHECK(parse_user_script(header("// @name Second\n// @description One\n// @description Two\n")).name == "N");
        CHECK(parse_user_script(header("// @description One\n// @description Two\n")).description == "One");
    }

    // Characterization: text and color variables take their default unquoted; a number with no list takes it as written.
    {
        auto style = [](std::string var) { return "/* ==UserStyle==\n@name S\n" + var + "\n==/UserStyle== */\na { x: /*[[v]]*/; }\n"; };
        CHECK(has(parse_user_css(style("@var text v \"V\" 'quoted text'")).sections[0].css, "x: quoted text;"));
        CHECK(has(parse_user_css(style("@var color v \"V\" \"#123\"")).sections[0].css, "x: #123;"));
        CHECK(has(parse_user_css(style("@var checkbox v \"V\" 0")).sections[0].css, "x: 0;"));
        CHECK(has(parse_user_css(style("@var checkbox v \"V\" yes")).sections[0].css, "x: 1;"));
        CHECK(has(parse_user_css(style("@var number v \"V\" 12")).sections[0].css, "x: 12;"));
        CHECK(has(parse_user_css(style("@var range v \"V\" [3, 0, 9]")).sections[0].css, "x: 3;"));
        CHECK(parse_user_css(style("@var select v \"V\" {a:1}")).error == "It has a \"select\" option, which Superbird does not support yet.");
        CHECK(parse_user_css(style("@var text v")).error == "A @var line in its header is missing a part.");
    }

    // A file's sites and whether it runs on an address: every section of a theme, a script's includes less its excludes.
    {
        auto theme = parse_user_css("/* ==UserStyle==\n@name T\n==/UserStyle== */\n@-moz-document domain(\"a.test\") { x{} }\n@-moz-document url-prefix(\"https://b.test/p\"), domain(\"c.test\") { y{} }\n");
        auto sites = site_patterns(theme);
        CHECK(sites.size() == 3 && sites[0].value == "a.test" && sites[1].kind == PatternKind::UrlPrefix && sites[2].value == "c.test");
        CHECK(applies(theme, "https://a.test/"));
        CHECK(applies(theme, "https://www.c.test/"));
        CHECK(applies(theme, "https://b.test/pq"));
        CHECK(!applies(theme, "https://b.test/q"));
        CHECK(!applies(theme, "file:///a.test"));
        auto global = parse_user_css("/* ==UserStyle==\n@name G\n==/UserStyle== */\nbody{}\n");
        CHECK(site_patterns(global).size() == 1 && site_patterns(global)[0].kind == PatternKind::All);
        CHECK(applies(global, "http://any.test/"));
        auto script = parse_user_script("// ==UserScript==\n// @name S\n// @match https://a.test/*\n// @include https://b.test/*\n// @exclude https://a.test/no*\n// ==/UserScript==\n");
        auto script_sites = site_patterns(script);
        CHECK(script_sites.size() == 2 && script_sites[0].kind == PatternKind::Match && script_sites[1].kind == PatternKind::Glob);
        CHECK(applies(script, "https://a.test/yes"));
        CHECK(!applies(script, "https://a.test/no"));
        CHECK(applies(script, "https://b.test/x"));
        CHECK(!applies(Parsed {}, "https://a.test/"));
    }

    if (failures) {
        std::fprintf(stderr, "%d failure(s)\n", failures);
        return 1;
    }
    std::printf("TestSiteCustomization: ok\n");
    return 0;
}
