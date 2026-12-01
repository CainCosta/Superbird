/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/Utf16StringBuilder.h>
#include <LibRegex/ECMAScriptRegex.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/Superbird/SiteCustomizationState.h>

#include <string>

namespace Web::Superbird {

static bool ecmascript_matcher(std::string_view pattern, bool ignore_case, std::string_view text)
{
    auto pattern_utf16 = Utf16String::from_utf8_with_replacement_character(StringView { pattern.data(), pattern.size() });
    auto regex = regex::ECMAScriptRegex::compile(pattern_utf16.utf16_view(), { .ignore_case = ignore_case, .unicode = true });
    if (regex.is_error())
        return false;
    auto text_utf16 = Utf16String::from_utf8_with_replacement_character(StringView { text.data(), text.size() });
    return regex.value().test(text_utf16.utf16_view(), 0) == regex::MatchResult::Match;
}

void use_ecmascript_regular_expressions()
{
    SiteCustomization::set_regex_matcher(ecmascript_matcher);
}

SiteCustomizations& SiteCustomizations::the()
{
    static auto* instance = new SiteCustomizations;
    use_ecmascript_regular_expressions();
    return *instance;
}

bool SiteCustomizations::set_from_json(StringView json)
{
    auto entries = SiteCustomization::entries_from_json(std::string_view { json.characters_without_null_termination(), json.length() });
    if (!entries.has_value())
        return false;
    m_entries = std::move(*entries);
    return true;
}

static bool entry_applies(SiteCustomization::Entry const& entry, DOM::Document const& document, std::string const& url)
{
    if (entry.no_frames) {
        auto navigable = document.navigable();
        if (!navigable || !navigable->is_top_level_traversable())
            return false;
    }
    return SiteCustomization::applies(entry.includes, entry.excludes, url);
}

Utf16String SiteCustomizations::theme_css_for(DOM::Document const& document) const
{
    if (m_entries.empty())
        return {};
    auto url_text = document.url().serialize();
    std::string url { url_text.bytes_as_string_view().characters_without_null_termination(), url_text.bytes_as_string_view().length() };

    Utf16StringBuilder css;
    for (auto const& entry : m_entries) {
        if (entry.kind != SiteCustomization::Kind::Theme || !entry_applies(entry, document, url))
            continue;
        if (!css.is_empty())
            css.append_ascii('\n');
        auto content = Utf16String::from_utf8_with_replacement_character(StringView { entry.content.data(), entry.content.size() });
        css.append(content.utf16_view());
    }
    return css.to_string();
}

Vector<Utf16String> SiteCustomizations::scripts_for(DOM::Document const& document) const
{
    Vector<Utf16String> scripts;
    if (m_entries.empty())
        return scripts;
    auto url_text = document.url().serialize();
    std::string url { url_text.bytes_as_string_view().characters_without_null_termination(), url_text.bytes_as_string_view().length() };

    for (auto const& entry : m_entries) {
        if (entry.kind == SiteCustomization::Kind::Script && entry_applies(entry, document, url))
            scripts.append(Utf16String::from_utf8_with_replacement_character(StringView { entry.content.data(), entry.content.size() }));
    }
    return scripts;
}

}
