/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace Superbird::Ai {

// What an AI is told when something is out of its reach. A tab it may not see answers like a tab that doesn't exist, so
// it cannot tell a private window from a closed tab.
inline constexpr std::string_view TAB_NOT_AVAILABLE = "That tab is not available.";
inline constexpr std::string_view ADDRESS_NOT_AVAILABLE = "That address is not available to AI. Only web pages (http and https), about:blank and the new tab page can be opened.";
inline constexpr std::string_view AI_IS_OFF = "AI is turned off in Superbird, or Superbird is not running. Turn AI on in Superbird settings, in the Superbird section.";
inline constexpr std::string_view APP_NOT_ALLOWED = "Superbird could not tell which program started this connection, so it does not answer it.";
inline constexpr std::string_view PASSWORD_FIELD_REFUSED = "That is a password field. Password fields are off limits to AI; ask the person to sign in themselves.";
inline constexpr std::string_view STOPPED_BY_USER = "The person using Superbird pressed Stop.";

// Whether a page at this address may be read or acted on by an AI: web pages, the blank page and the new tab page.
// Everything else is the browser's own business (its settings and password manager pages), local files, or a script,
// data or blob address that could carry what the page holds out of reach.
bool is_address_available(std::string_view address);

// What a person or an AI typed as an address, made into one that can be opened: an address that names no scheme
// ("example.com/page") is a web address. Nothing when the result would not be available.
std::optional<std::string> normalize_address(std::string_view address);

// What the browser knows of a tab that decides whether an AI may use it.
struct TabFacts {
    bool is_private { false };
    std::string address;
};

// Nothing when an AI may use the tab, otherwise the words to tell it.
std::optional<std::string_view> why_tab_is_not_available(TabFacts const&);

// Nothing when a theme an AI made only restyles, otherwise why not. An AI's theme saves without asking and applies on
// every visit, so it may load nothing from the network (no url() but data:, no @import, no image-set()): with a load,
// a rule such as input[value^="a"] would tell a server what a page holds. CSS escapes outside strings are refused too,
// as they could spell those out of sight.
std::optional<std::string> why_ai_theme_css_is_refused(std::string_view css);

// How a theme names a site it applies to: @-moz-document domain(), url(), url-prefix(), regexp(), or anything else.
enum class AiThemeSite {
    Domain,
    Url,
    UrlPrefix,
    Regexp,
    Other,
};

// Nothing when a theme an AI made may apply to the sites one of its conditions names, otherwise why not. Only a named
// site (domain("example.com")), or an address or address prefix that names its site, is taken: a regexp(), a
// domain("com") or a url-prefix("https://") could apply to every site, and a regular expression an AI wrote could also
// take the browser a long time to match.
std::optional<std::string> why_ai_theme_site_is_refused(AiThemeSite, std::string_view value);

// How a script names a site it runs on: an @match pattern, an @include with * wildcards, or anything else (a regular
// expression, or every site).
enum class AiScriptSite {
    Match,
    Glob,
    Other,
};

// Nothing when a script an AI saves or switches on may run on the sites one of its includes names, otherwise why not.
// A script saves without asking and runs on every visit to its sites, so it must name them with @match:
// "*://*.example.com/*" is taken, while "*://*/*", "https://*/*", "*://*.co.uk/*" (a suffix, by `is_public_suffix`),
// any @include and regular expressions could run it on sites it does not name.
std::optional<std::string> why_ai_script_site_is_refused(AiScriptSite, std::string_view value, std::function<bool(std::string_view host)> const& is_public_suffix);

// Whether an address is a web address on the public internet, by its scheme and host: https, and not the computer
// itself or its local network (localhost, .local, and private or link-local IP addresses). The host is not looked up.
bool is_public_web_address(std::string_view address);

// A key an AI asked to press: a name ("Enter", "ArrowDown", "a") with modifiers in front ("Ctrl+a", "Shift+Tab",
// "Meta+Enter"). The key goes to the page only, never to the browser's own shortcuts, so Ctrl+W does not close a tab.
struct KeyPress {
    std::string key;
    bool shift { false };
    bool ctrl { false };
    bool alt { false };
    // The Command key on a Mac, the Windows or Super key elsewhere.
    bool meta { false };
};
// The press as words, such as "Ctrl+Shift+a".
std::string describe_key_press(KeyPress const&);

// Nothing when the words do not name a key Superbird presses.
std::optional<KeyPress> parse_key_press(std::string_view);

}
