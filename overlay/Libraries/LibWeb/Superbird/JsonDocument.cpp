/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/StringBuilder.h>
#include <AK/StringView.h>
#include <AK/Utf16String.h>
#include <LibFetch/Fetch/Infrastructure/HTTP/MIME.h>
#include <LibGC/Heap.h>
#include <LibTextCodec/Decoder.h>
#include <LibURL/URL.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/DocumentFragment.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/DOM/ElementFactory.h>
#include <LibWeb/Fetch/Infrastructure/HTTP/Bodies.h>
#include <LibWeb/Fetch/Infrastructure/HTTP/ResponseView.h>
#include <LibWeb/HTML/BrowsingContext.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/HTML/NavigationParams.h>
#include <LibWeb/HTML/Parser/HTMLParser.h>
#include <LibWeb/HTML/Scripting/Environments.h>
#include <LibWeb/HTML/Window.h>
#include <LibWeb/Namespace.h>
#include <LibWeb/Superbird/JsonDocument.h>
#include <LibWeb/Superbird/JsonView.h>
#include <LibWeb/Superbird/ViewerPage.h>

#include <string_view>

namespace Web::Superbird {

namespace {

// Bigger documents skip the tree, which would be millions of elements, and open on the formatted text.
constexpr size_t max_tree_source_size = 2 * MiB;
// Bigger still, and the viewer steps aside for plain text, which is all a document that size can usefully be.
constexpr size_t max_viewer_source_size = 32 * MiB;
// Indenting can make the formatted text far bigger than the source (a deeply nested array of numbers grows by hundreds
// of times), so laying out stops once the formatted text outgrows the source by this much, and the page shows the raw
// text. A tree whose markup passes its cap (a long flat array, say, at tens of bytes of markup per value) would take
// many seconds to build (a 32 MiB tree took about seven), so the page opens on the formatted text instead.
constexpr size_t max_pretty_growth = 8;
constexpr size_t max_tree_html_size = 8 * MiB;

constexpr auto page_shell = u""
                            "<!DOCTYPE html>"
                            "<html><head>"
                            "<meta name=\"color-scheme\" content=\"light dark\">"
                            "<style id=\"superbird-json-style\">"
                            ":root { --sbj-fg: #1f2328; --sbj-muted: #59636e; --sbj-bg: #ffffff; --sbj-subtle: #f6f8fa; --sbj-border: #d1d9e0;"
                            "  --sbj-link: #0969da; --sbj-key: #8250df; --sbj-string: #0a3069; --sbj-number: #0550ae; --sbj-literal: #cf222e; --sbj-error: #d1242f; }"
                            "@media (prefers-color-scheme: dark) {"
                            "  :root { --sbj-fg: #f0f6fc; --sbj-muted: #9198a1; --sbj-bg: #0d1117; --sbj-subtle: #151b23; --sbj-border: #3d444d;"
                            "    --sbj-link: #4493f8; --sbj-key: #d2a8ff; --sbj-string: #a5d6ff; --sbj-number: #79c0ff; --sbj-literal: #ff7b72; --sbj-error: #f85149; } }"
                            "html { background: var(--sbj-bg); color: var(--sbj-fg); }"
                            "body { margin: 0; font: 13px/1.6 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; }"
                            ".sbj-switch { position: absolute; opacity: 0; pointer-events: none; }"
                            ".sbj-bar { position: sticky; top: 0; z-index: 1; display: flex; align-items: center; gap: 12px; padding: 8px 16px;"
                            "  background: var(--sbj-subtle); border-bottom: 1px solid var(--sbj-border);"
                            "  font: 13px/1.5 -apple-system, BlinkMacSystemFont, \"Segoe UI\", \"Noto Sans\", Helvetica, Arial, sans-serif; }"
                            ".sbj-name { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-weight: 600; }"
                            ".sbj-tabs { display: flex; border: 1px solid var(--sbj-border); border-radius: 6px; overflow: hidden; }"
                            ".sbj-tabs label { padding: 3px 12px; cursor: pointer; color: var(--sbj-muted); user-select: none; }"
                            ".sbj-tabs label + label { border-left: 1px solid var(--sbj-border); }"
                            "#superbird-json-show-tree:checked ~ .sbj-bar label[for=superbird-json-show-tree],"
                            "#superbird-json-show-pretty:checked ~ .sbj-bar label[for=superbird-json-show-pretty],"
                            "#superbird-json-show-raw:checked ~ .sbj-bar label[for=superbird-json-show-raw] {"
                            "  background: var(--sbj-bg); color: var(--sbj-fg); font-weight: 600; }"
                            ".sbj-download { color: var(--sbj-link); text-decoration: none; padding: 3px 4px; }"
                            ".sbj-download:hover { text-decoration: underline; }"
                            "main > section { display: none; padding: 12px 16px 48px; }"
                            "#superbird-json-show-tree:checked ~ main #superbird-json-tree,"
                            "#superbird-json-show-pretty:checked ~ main #superbird-json-pretty,"
                            "#superbird-json-show-raw:checked ~ main #superbird-json-raw { display: block; }"
                            "main pre { margin: 0; white-space: pre-wrap; word-wrap: break-word; }"
                            ".sbj-note { margin: 0 0 12px; color: var(--sbj-muted); font-family: -apple-system, BlinkMacSystemFont, \"Segoe UI\", sans-serif; }"
                            ".sbj-note.sbj-error { color: var(--sbj-error); }"
                            ".json-tree, .json-tree ul { list-style: none; margin: 0; padding: 0; }"
                            ".json-tree ul { padding-left: 20px; border-left: 1px dotted var(--sbj-border); margin-left: 5px; }"
                            ".json-tree li { white-space: pre-wrap; word-wrap: break-word; }"
                            ".json-tree summary { cursor: pointer; }"
                            ".json-tree details:not([open]) > summary .json-brace::after { content: \" \\2026\"; color: var(--sbj-muted); }"
                            ".json-tree details[open] > summary .json-count { display: none; }"
                            ".json-count { color: var(--sbj-muted); margin-left: 6px; }"
                            ".json-key { color: var(--sbj-key); }"
                            ".json-string { color: var(--sbj-string); }"
                            "a.json-string { text-decoration: none; }"
                            "a.json-string:hover { text-decoration: underline; }"
                            ".json-number { color: var(--sbj-number); }"
                            ".json-bool, .json-null { color: var(--sbj-literal); }"
                            ".json-brace { color: var(--sbj-muted); }"
                            "</style>"
                            "</head><body>"
                            "<input type=\"radio\" class=\"sbj-switch\" name=\"superbird-json-view\" id=\"superbird-json-show-tree\">"
                            "<input type=\"radio\" class=\"sbj-switch\" name=\"superbird-json-view\" id=\"superbird-json-show-pretty\">"
                            "<input type=\"radio\" class=\"sbj-switch\" name=\"superbird-json-view\" id=\"superbird-json-show-raw\">"
                            "<div class=\"sbj-bar\">"
                            "<span class=\"sbj-name\" id=\"superbird-json-name\"></span>"
                            "<span class=\"sbj-tabs\">"
                            "<label for=\"superbird-json-show-tree\">Tree</label>"
                            "<label for=\"superbird-json-show-pretty\">Formatted</label>"
                            "<label for=\"superbird-json-show-raw\">Raw</label>"
                            "</span>"
                            "<a class=\"sbj-download\" id=\"superbird-json-download\" download>Download</a>"
                            "</div>"
                            "<main>"
                            "<section id=\"superbird-json-tree\"></section>"
                            "<section id=\"superbird-json-pretty\"><pre id=\"superbird-json-pretty-text\"></pre></section>"
                            "<section id=\"superbird-json-raw\"><pre id=\"superbird-json-raw-text\"></pre></section>"
                            "</main>"
                            "</body></html>"sv;

void add_note(DOM::Document& document, DOM::Element& section, Utf16View text, bool is_error)
{
    auto note = MUST(DOM::create_element(document, "p"_utf16_fly_string, Namespace::HTML));
    note->set_attribute_value("class"_utf16_fly_string, is_error ? u"sbj-note sbj-error"_utf16 : u"sbj-note"_utf16);
    MUST(note->set_text_content(Utf16String::from_utf16(text)));
    section.insert_before(note, section.first_child());
}

void build_page(DOM::Document& document, String const& json, URL::URL const& url)
{
    auto parser = HTML::HTMLParser::create_for_decoded_string(document, Utf16View { page_shell }, HTML::ParserScriptingMode::Disabled, u"UTF-8"sv);
    parser->run(url);

    keep_viewer_style(document, u"superbird-json-style"sv);

    auto tree = document.get_element_by_id(u"superbird-json-tree"sv);
    auto pretty_section = document.get_element_by_id(u"superbird-json-pretty"sv);
    auto pretty = document.get_element_by_id(u"superbird-json-pretty-text"sv);
    auto raw_section = document.get_element_by_id(u"superbird-json-raw"sv);
    auto raw = document.get_element_by_id(u"superbird-json-raw-text"sv);
    auto name = document.get_element_by_id(u"superbird-json-name"sv);
    auto download = document.get_element_by_id(u"superbird-json-download"sv);
    if (!tree || !pretty_section || !pretty || !raw_section || !raw || !name || !download)
        return;

    auto filename = url.basename();
    // A URL with no file name (an API's root, say) is named for its host, so a query or a token in it isn't shown.
    if (filename.is_empty())
        filename = url.serialized_host();
    if (filename.is_empty())
        filename = "JSON"sv;
    auto filename_utf16 = Utf16String::from_utf8_with_replacement_character(filename);
    MUST(name->set_text_content(filename_utf16));
    MUST(document.set_title(filename_utf16));
    MUST(raw->set_text_content(Utf16String::from_utf8(json)));

    // A local file is already on disk, so it only gets a download link when it came from the web.
    if (url.scheme() == "file"sv) {
        download->remove();
    } else {
        download->set_attribute_value("href"_utf16_fly_string, Utf16String::from_utf8(url.serialize()));
        download->set_attribute_value("download"_utf16_fly_string, filename_utf16);
    }

    auto select = [&](Utf16View id) {
        if (auto tab = document.get_element_by_id(id))
            tab->set_attribute_value("checked"_utf16_fly_string, Utf16String {});
    };

    auto json_view = json.bytes_as_string_view();
    bool build_tree = json_view.length() <= max_tree_source_size;
    ::Superbird::JsonView::Options options;
    options.build_tree = build_tree;
    options.max_tree_size = max_tree_html_size;
    options.max_pretty_size = json_view.length() * max_pretty_growth + 1 * MiB;
    std::string_view source { json_view.characters_without_null_termination(), json_view.length() };
    // A body whose length wasn't known up front (most web responses) is held to the viewer's limit here.
    auto result = json_view.length() > max_viewer_source_size
        ? ::Superbird::JsonView::Result { {}, ::Superbird::JsonView::Failure::TooLarge }
        : ::Superbird::JsonView::render(source, options);
    // A tree too big to show is dropped, and the formatted text tried on its own.
    if (!result.rendering.has_value() && result.failure == ::Superbird::JsonView::Failure::TooLarge && build_tree) {
        build_tree = false;
        options.build_tree = false;
        result = ::Superbird::JsonView::render(source, options);
    }
    auto& rendering = result.rendering;
    if (!rendering.has_value()) {
        // No views to build: show it as it came, and say why on every view, including the one it opens on.
        Utf16View message;
        bool is_error = false;
        switch (result.failure) {
        case ::Superbird::JsonView::Failure::Invalid:
            message = u"This isn't valid JSON, so it's shown as it came."sv;
            is_error = true;
            break;
        case ::Superbird::JsonView::Failure::TooDeep:
            message = u"This JSON nests too deeply to lay out, so it's shown as it came."sv;
            break;
        case ::Superbird::JsonView::Failure::TooLarge:
            message = u"This JSON is too big to lay out, so it's shown as it came."sv;
            break;
        }
        add_note(document, *tree, message, is_error);
        add_note(document, *pretty_section, message, is_error);
        add_note(document, *raw_section, message, is_error);
        select(u"superbird-json-show-raw"sv);
        return;
    }

    MUST(pretty->set_text_content(Utf16String::from_utf8_with_replacement_character(StringView { rendering->pretty_text.data(), rendering->pretty_text.size() }, Utf16String::WithBOMHandling::No)));

    if (!build_tree) {
        // The note goes on the formatted view too, since that's the one the page opens on.
        constexpr auto message = u"This file is too big for the tree. The formatted view shows all of it."sv;
        add_note(document, *tree, message, false);
        add_note(document, *pretty_section, message, false);
        select(u"superbird-json-show-pretty"sv);
        return;
    }

    // Every piece of text in the tree was escaped when it was written, so it goes in as it is.
    auto html = Utf16String::from_utf8_with_replacement_character(StringView { rendering->tree_html.data(), rendering->tree_html.size() }, Utf16String::WithBOMHandling::No);
    auto fragment = HTML::HTMLParser::parse_html_fragment(GC::Ref { *tree }, html, HTML::HTMLParser::AllowDeclarativeShadowRoots::No, HTML::ParserScriptingMode::Inert);
    if (fragment.is_error()) {
        select(u"superbird-json-show-pretty"sv);
        return;
    }
    MUST(tree->append_child(*fragment.value()));
    select(u"superbird-json-show-tree"sv);
}

}

bool shows_json_viewer(HTML::NavigationParams const& navigation_params)
{
    if (!navigation_params.navigable || !navigation_params.navigable->is_top_level_traversable())
        return false;
    auto length = navigation_params.response->body_length();
    return !length.has_value() || *length <= max_viewer_source_size;
}

WebIDL::ExceptionOr<GC::Ref<DOM::Document>> load_json_document(HTML::NavigationParams const& navigation_params, MimeSniff::MimeType const& type)
{
    auto document = TRY(DOM::Document::create_and_initialize(DOM::Document::Type::HTML, "text/html"_utf16_fly_string, navigation_params));
    document->set_quirks_mode(DOM::QuirksMode::No);

    // Like the Markdown page, this keeps the response's policy container and runs no scripts.
    document->set_active_sandboxing_flag_set(navigation_params.final_sandboxing_flag_set | HTML::SandboxingFlagSet::SandboxedScripts);

    auto url = navigation_params.response->url().value();
    auto process_body = GC::create_function(GC::Heap::the(), GC::captures(document, url), [](auto& document, auto& url, ByteBuffer data) {
        // JSON text is UTF-8 (RFC 8259), whatever a charset parameter says; a byte order mark is skipped.
        auto json = TextCodec::decode_to_utf8(data, *TextCodec::decoder_for("UTF-8"sv)).release_value_but_fixme_should_propagate_errors();
        auto build = GC::create_function(GC::Heap::the(), GC::captures(document, url, json), [](auto& document, auto& url, auto& json) {
            build_page(*document, json, url);
        });
        if (document->ready_to_run_scripts())
            build->function()();
        else
            document->set_deferred_parser_start(build);
    });
    (void)type;

    auto process_body_error = GC::create_function(GC::Heap::the(), [](JS::Value) {
        dbgln("Superbird: Could not read the body of a JSON document.");
    });

    auto& realm = document->relevant_settings_object().realm();
    navigation_params.response->body()->fully_read(realm, process_body, process_body_error, GC::Ref { realm.global_object() });

    return document;
}

}
