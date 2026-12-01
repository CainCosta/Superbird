/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Per-site themes (UserCSS, the format Stylus uses) and user scripts (the ==UserScript== header Tampermonkey and
// Greasemonkey use). This file reads both, decides which URLs they apply to, and turns them into what the web content
// process runs. It depends on nothing but the standard library, so the browser's UI, the web content process and the
// unit tests all use it.
// The browser's UI links these from LibWeb, which hides its symbols unless they are marked, and this file cannot include
// LibWeb's export header and stay usable on its own.
#pragma GCC visibility push(default)

namespace Web::Superbird::SiteCustomization {

enum class Kind : uint8_t {
    Theme,
    Script,
};

enum class PatternKind : uint8_t {
    All,
    // A Chrome match pattern: "*://*.example.com/path/*".
    Match,
    // A Greasemonkey @include with * wildcards.
    Glob,
    // "/regular expression/flags".
    Regex,
    // The four conditions of @-moz-document.
    Url,
    UrlPrefix,
    Domain,
    RegexpAnchored,
};

struct UrlPattern {
    PatternKind kind { PatternKind::All };
    std::string value;
};

// Regular expressions are run by whoever installs this, since the browser is built without exceptions, which the C++
// library's regular expressions need to report a bad pattern. The matcher answers whether the text matches the
// ECMAScript pattern, and false for a pattern it cannot compile.
using RegexMatcher = bool (*)(std::string_view pattern, bool ignore_case, std::string_view text);
void set_regex_matcher(RegexMatcher);

bool matches(UrlPattern const&, std::string_view url);
// Whether a URL is one of the includes and none of the excludes. Only http and https pages ever apply.
bool applies(std::vector<UrlPattern> const& includes, std::vector<UrlPattern> const& excludes, std::string_view url);

enum class RunAt : uint8_t {
    Start,
    Ready,
    Idle,
};

struct ThemeSection {
    std::vector<UrlPattern> patterns;
    std::string css;
};

// What a file says about itself. A file Superbird will not run has `error`, in words for the person who installed it.
struct Parsed {
    Kind kind { Kind::Theme };
    std::string name;
    std::string name_space;
    std::string version;
    std::string description;
    std::string author;
    std::vector<UrlPattern> includes;
    std::vector<UrlPattern> excludes;
    RunAt run_at { RunAt::Idle };
    bool no_frames { false };
    std::vector<std::string> requires_;
    // Themes: the style rules, grouped by the @-moz-document that holds them.
    std::vector<ThemeSection> sections;
    // Scripts: the code after the header.
    std::string script_body;
    std::string error;
};

Parsed parse_user_css(std::string_view source);
Parsed parse_user_script(std::string_view source);
inline Parsed parse(Kind kind, std::string_view source) { return kind == Kind::Theme ? parse_user_css(source) : parse_user_script(source); }
// The sites a file names: every condition of a theme's sections, or a script's includes.
std::vector<UrlPattern> site_patterns(Parsed const&);
// Whether a theme or script runs on an address: a theme when any of its sections applies, a script by its includes and
// excludes.
bool applies(Parsed const&, std::string_view url);
// Whether the text looks like a UserCSS or a user script file, for telling what a page the person opened is.
std::optional<Kind> kind_of_source(std::string_view source);

// Marks every declaration of a style rule !important. The engine puts a theme in the user origin, which stands below
// the page's own rules unless they are important, and this is what lets a theme win without its author writing it.
// Declarations of @keyframes, @font-face and the like are left as they are, since !important voids them there.
std::string force_important(std::string_view css);

// The code a script runs as: its header's libraries, GM_addStyle and GM_info, and the wait for the moment it asked for.
std::string compose_script(Parsed const&, std::vector<std::string> const& required_sources);

// One thing for the web content process to apply: a section of a theme or a script.
struct Entry {
    int64_t id { 0 };
    Kind kind { Kind::Theme };
    std::vector<UrlPattern> includes;
    std::vector<UrlPattern> excludes;
    bool no_frames { false };
    // A theme's CSS with every declaration forced important, or a script's composed code.
    std::string content;
};

std::string entries_to_json(std::vector<Entry> const&);
std::optional<std::vector<Entry>> entries_from_json(std::string_view);

// Escapes text as the inside of a JSON string, and as one JavaScript also reads.
std::string json_escape(std::string_view);

}

#pragma GCC visibility pop
