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
#include <LibWeb/DOM/Attr.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/DocumentFragment.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/DOM/ElementFactory.h>
#include <LibWeb/DOM/Text.h>
#include <LibWeb/Fetch/Infrastructure/HTTP/Bodies.h>
#include <LibWeb/Fetch/Infrastructure/HTTP/ResponseView.h>
#include <LibWeb/HTML/BrowsingContext.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/HTML/NavigationParams.h>
#include <LibWeb/HTML/Parser/HTMLParser.h>
#include <LibWeb/HTML/Scripting/Environments.h>
#include <LibWeb/HTML/Window.h>
#include <LibWeb/Namespace.h>
#include <LibWeb/Superbird/Markdown.h>
#include <LibWeb/Superbird/MarkdownDocument.h>
#include <LibWeb/Superbird/ViewerPage.h>

#include <string_view>

namespace Web::Superbird {

bool is_markdown_mime_type(MimeSniff::MimeType const& type)
{
    return type.essence() == "text/markdown"sv || type.essence() == "text/x-markdown"sv;
}

bool is_extra_plain_text_mime_type(MimeSniff::MimeType const& type)
{
    if (type.type() == "text"sv) {
        // An event stream never ends, so it can't be shown as a document that waits for its whole body.
        // Calendar invites, contacts and rich text are meant for other apps, so they still download, as in other
        // browsers.
        static constexpr StringView downloaded_text_types[] = {
            "text/calendar"sv, "text/directory"sv, "text/event-stream"sv, "text/pdf"sv, "text/rtf"sv,
            "text/vcard"sv, "text/x-vcalendar"sv, "text/x-vcard"sv
        };
        for (auto downloaded : downloaded_text_types) {
            if (type.essence() == downloaded)
                return false;
        }
        return !is_markdown_mime_type(type) && !type.is_html() && !type.is_xml();
    }
    static constexpr StringView application_text_types[] = {
        "application/graphql"sv, "application/sql"sv, "application/toml"sv, "application/typescript"sv,
        "application/x-csh"sv, "application/x-httpd-php"sv, "application/x-perl"sv, "application/x-python"sv,
        "application/x-ruby"sv, "application/x-sh"sv, "application/x-shellscript"sv, "application/x-tex"sv,
        "application/x-toml"sv, "application/x-typescript"sv, "application/x-yaml"sv, "application/yaml"sv
    };
    for (auto text_type : application_text_types) {
        if (type.essence() == text_type)
            return true;
    }
    return false;
}

namespace {

// The page around the rendered Markdown. The two radio buttons switch between the preview and the source without
// script, since the page runs none.
constexpr auto page_shell = u""
                            "<!DOCTYPE html>"
                            "<html><head>"
                            "<meta name=\"color-scheme\" content=\"light dark\">"
                            "<style id=\"superbird-md-style\">"
                            ":root { --sbmd-fg: #1f2328; --sbmd-muted: #59636e; --sbmd-bg: #ffffff; --sbmd-subtle: #f6f8fa;"
                            "  --sbmd-border: #d1d9e0; --sbmd-link: #0969da; --sbmd-code: rgba(129, 139, 152, 0.12); --sbmd-accent: #0969da; }"
                            "@media (prefers-color-scheme: dark) {"
                            "  :root { --sbmd-fg: #f0f6fc; --sbmd-muted: #9198a1; --sbmd-bg: #0d1117; --sbmd-subtle: #151b23;"
                            "    --sbmd-border: #3d444d; --sbmd-link: #4493f8; --sbmd-code: rgba(101, 108, 118, 0.2); --sbmd-accent: #4493f8; } }"
                            "html { background: var(--sbmd-bg); color: var(--sbmd-fg); }"
                            "body { margin: 0; font: 16px/1.5 -apple-system, BlinkMacSystemFont, \"Segoe UI\", \"Noto Sans\", Helvetica, Arial, sans-serif;"
                            "  word-wrap: break-word; }"
                            ".sbmd-switch { position: absolute; opacity: 0; pointer-events: none; }"
                            ".sbmd-bar { position: sticky; top: 0; z-index: 1; display: flex; align-items: center; gap: 12px;"
                            "  padding: 8px 16px; background: var(--sbmd-subtle); border-bottom: 1px solid var(--sbmd-border); font-size: 13px; }"
                            ".sbmd-name { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-weight: 600; }"
                            ".sbmd-tabs { display: flex; border: 1px solid var(--sbmd-border); border-radius: 6px; overflow: hidden; }"
                            ".sbmd-tabs label { padding: 3px 12px; cursor: pointer; color: var(--sbmd-muted); user-select: none; }"
                            ".sbmd-tabs label + label { border-left: 1px solid var(--sbmd-border); }"
                            "#superbird-md-show-preview:checked ~ .sbmd-bar label[for=superbird-md-show-preview],"
                            "#superbird-md-show-source:checked ~ .sbmd-bar label[for=superbird-md-show-source] {"
                            "  background: var(--sbmd-bg); color: var(--sbmd-fg); font-weight: 600; }"
                            "#superbird-md-show-preview:focus-visible ~ .sbmd-bar label[for=superbird-md-show-preview],"
                            "#superbird-md-show-source:focus-visible ~ .sbmd-bar label[for=superbird-md-show-source] {"
                            "  outline: 2px solid var(--sbmd-accent); outline-offset: -2px; }"
                            ".sbmd-download { color: var(--sbmd-link); text-decoration: none; padding: 3px 4px; }"
                            ".sbmd-download:hover { text-decoration: underline; }"
                            "#superbird-md-show-source:checked ~ main #superbird-md-preview,"
                            "#superbird-md-show-preview:checked ~ main #superbird-md-source { display: none; }"
                            "main { box-sizing: border-box; max-width: 980px; margin: 0 auto; padding: 32px 32px 64px; }"
                            "#superbird-md-source { margin: 0; white-space: pre-wrap; font: 13px/1.6 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; }"
                            ".markdown-body > :first-child { margin-top: 0; }"
                            ".markdown-body a { color: var(--sbmd-link); text-decoration: none; }"
                            ".markdown-body a:hover { text-decoration: underline; }"
                            ".markdown-body p, .markdown-body blockquote, .markdown-body ul, .markdown-body ol, .markdown-body dl,"
                            ".markdown-body table, .markdown-body pre, .markdown-body details { margin: 0 0 16px; }"
                            ".markdown-body h1, .markdown-body h2, .markdown-body h3, .markdown-body h4, .markdown-body h5, .markdown-body h6 {"
                            "  margin: 24px 0 16px; font-weight: 600; line-height: 1.25; }"
                            ".markdown-body h1 { font-size: 2em; padding-bottom: 0.3em; border-bottom: 1px solid var(--sbmd-border); }"
                            ".markdown-body h2 { font-size: 1.5em; padding-bottom: 0.3em; border-bottom: 1px solid var(--sbmd-border); }"
                            ".markdown-body h3 { font-size: 1.25em; }"
                            ".markdown-body h4 { font-size: 1em; }"
                            ".markdown-body h5 { font-size: 0.875em; }"
                            ".markdown-body h6 { font-size: 0.85em; color: var(--sbmd-muted); }"
                            ".markdown-body hr { height: 4px; padding: 0; margin: 24px 0; background: var(--sbmd-border); border: 0; }"
                            ".markdown-body blockquote { padding: 0 1em; color: var(--sbmd-muted); border-left: 4px solid var(--sbmd-border); margin-left: 0; margin-right: 0; }"
                            ".markdown-body ul, .markdown-body ol { padding-left: 2em; }"
                            ".markdown-body li + li { margin-top: 0.25em; }"
                            ".markdown-body li > p { margin-top: 16px; }"
                            ".markdown-body ul ul, .markdown-body ul ol, .markdown-body ol ol, .markdown-body ol ul { margin-bottom: 0; }"
                            ".markdown-body .contains-task-list { list-style: none; padding-left: 1.5em; }"
                            ".markdown-body .task-list-item input { margin: 0 0.4em 0.2em -1.4em; vertical-align: middle; }"
                            ".markdown-body code, .markdown-body tt, .markdown-body kbd, .markdown-body pre {"
                            "  font-family: ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; font-size: 85%; }"
                            ".markdown-body code { padding: 0.2em 0.4em; background: var(--sbmd-code); border-radius: 6px; }"
                            ".markdown-body pre { padding: 16px; overflow: auto; line-height: 1.45; background: var(--sbmd-subtle); border-radius: 6px; }"
                            ".markdown-body pre code { padding: 0; background: transparent; font-size: 100%; border-radius: 0; }"
                            ".markdown-body kbd { padding: 3px 5px; border: 1px solid var(--sbmd-border); border-bottom-width: 2px; border-radius: 6px; background: var(--sbmd-subtle); }"
                            ".markdown-body table { border-collapse: collapse; display: block; width: max-content; max-width: 100%; overflow: auto; }"
                            ".markdown-body th, .markdown-body td { padding: 6px 13px; border: 1px solid var(--sbmd-border); }"
                            ".markdown-body th { font-weight: 600; }"
                            ".markdown-body tr:nth-child(2n) { background: var(--sbmd-subtle); }"
                            ".markdown-body img, .markdown-body video { max-width: 100%; box-sizing: content-box; }"
                            ".markdown-body .front-matter { color: var(--sbmd-muted); }"
                            ".markdown-body summary { cursor: pointer; }"
                            ".markdown-body mark { background: #fff8c5; color: #1f2328; }"
                            ".markdown-body .sbmd-remote-image { display: inline-block; padding: 0 6px; border: 1px dashed var(--sbmd-border);"
                            "  border-radius: 4px; color: var(--sbmd-muted); font-size: 85%; line-height: 1.6; }"
                            ".sbmd-note { margin: 0 0 16px; padding: 8px 12px; border: 1px solid var(--sbmd-border); border-radius: 6px;"
                            "  background: var(--sbmd-subtle); color: var(--sbmd-muted); font-size: 14px; }"
                            "</style>"
                            "</head><body>"
                            "<input type=\"radio\" class=\"sbmd-switch\" name=\"superbird-md-view\" id=\"superbird-md-show-preview\" checked>"
                            "<input type=\"radio\" class=\"sbmd-switch\" name=\"superbird-md-view\" id=\"superbird-md-show-source\">"
                            "<div class=\"sbmd-bar\">"
                            "<span class=\"sbmd-name\" id=\"superbird-md-name\"></span>"
                            "<span class=\"sbmd-tabs\">"
                            "<label for=\"superbird-md-show-preview\">Preview</label>"
                            "<label for=\"superbird-md-show-source\">Source</label>"
                            "</span>"
                            "<a class=\"sbmd-download\" id=\"superbird-md-download\" download>Download</a>"
                            "</div>"
                            "<main>"
                            "<article class=\"markdown-body\" id=\"superbird-md-preview\"></article>"
                            "<pre id=\"superbird-md-source\"></pre>"
                            "</main>"
                            "</body></html>"sv;

// Raw HTML in Markdown is allowed through only as these elements, which is close to what GitHub keeps.
constexpr StringView allowed_elements[] = {
    "a"sv, "abbr"sv, "article"sv, "aside"sv, "audio"sv, "b"sv, "bdi"sv, "bdo"sv, "blockquote"sv, "br"sv, "caption"sv,
    "center"sv, "cite"sv, "code"sv, "col"sv, "colgroup"sv, "dd"sv, "del"sv, "details"sv, "dfn"sv, "div"sv, "dl"sv,
    "dt"sv, "em"sv, "figcaption"sv, "figure"sv, "footer"sv, "h1"sv, "h2"sv, "h3"sv, "h4"sv, "h5"sv, "h6"sv,
    "header"sv, "hr"sv, "i"sv, "img"sv, "input"sv, "ins"sv, "kbd"sv, "li"sv, "mark"sv, "nav"sv, "ol"sv, "p"sv,
    "picture"sv, "pre"sv, "q"sv, "rp"sv, "rt"sv, "ruby"sv, "s"sv, "samp"sv, "section"sv, "small"sv, "source"sv,
    "span"sv, "strike"sv, "strong"sv, "sub"sv, "summary"sv, "sup"sv, "table"sv, "tbody"sv, "td"sv, "tfoot"sv,
    "th"sv, "thead"sv, "time"sv, "tr"sv, "tt"sv, "u"sv, "ul"sv, "var"sv, "video"sv, "wbr"sv
};

// These go with everything inside them. Any other element is replaced by its contents.
constexpr StringView dropped_elements[] = {
    "applet"sv, "base"sv, "button"sv, "canvas"sv, "datalist"sv, "dialog"sv, "embed"sv, "frame"sv, "frameset"sv,
    "head"sv, "iframe"sv, "link"sv, "math"sv, "meta"sv, "noembed"sv, "noframes"sv, "noscript"sv, "object"sv,
    "optgroup"sv, "option"sv, "param"sv, "portal"sv, "script"sv, "select"sv, "slot"sv, "style"sv, "svg"sv,
    "template"sv, "textarea"sv, "title"sv, "track"sv
};

constexpr StringView allowed_attributes[] = {
    "abbr"sv, "align"sv, "alt"sv, "border"sv, "cellpadding"sv, "cellspacing"sv, "checked"sv, "cite"sv, "class"sv,
    "colspan"sv, "controls"sv, "datetime"sv, "decoding"sv, "dir"sv, "disabled"sv, "headers"sv, "height"sv,
    "href"sv, "id"sv, "lang"sv, "loading"sv, "loop"sv, "media"sv, "muted"sv, "name"sv, "nowrap"sv, "open"sv,
    "playsinline"sv, "poster"sv, "reversed"sv, "rowspan"sv, "scope"sv, "sizes"sv, "span"sv, "src"sv, "srcset"sv,
    "start"sv, "title"sv, "type"sv, "valign"sv, "value"sv, "width"sv
};

constexpr StringView url_attributes[] = { "cite"sv, "href"sv, "poster"sv, "src"sv };

template<size_t N>
bool contains(StringView const (&list)[N], Utf16FlyString const& name)
{
    for (auto entry : list) {
        if (name == entry)
            return true;
    }
    return false;
}

// Links may go to the web, to email, or (from a local file) to other local files. Anything else, javascript: and
// data: included, is dropped.
bool is_allowed_url(StringView value, bool allow_file_urls)
{
    StringBuilder cleaned;
    for (auto c : value) {
        // URL parsing ignores tabs and newlines inside a URL, and leading or trailing controls and spaces.
        if (c == '\t' || c == '\n' || c == '\r')
            continue;
        cleaned.append(c);
    }
    auto url = cleaned.string_view().trim_whitespace();
    while (!url.is_empty() && static_cast<u8>(url[0]) <= 0x20)
        url = url.substring_view(1);

    for (size_t i = 0; i < url.length(); ++i) {
        auto c = url[i];
        if (c == '/' || c == '?' || c == '#')
            return true;
        if (c == ':') {
            auto scheme = url.substring_view(0, i);
            if (scheme.equals_ignoring_ascii_case("http"sv) || scheme.equals_ignoring_ascii_case("https"sv) || scheme.equals_ignoring_ascii_case("mailto"sv))
                return true;
            return allow_file_urls && scheme.equals_ignoring_ascii_case("file"sv);
        }
    }
    return true;
}

// Whether a URL in a local file reaches beyond the disk: anything with a scheme other than file:, and network-path
// references like //host/image.png.
bool is_remote_url(StringView value)
{
    StringBuilder cleaned;
    for (auto c : value) {
        // As in is_allowed_url: URL parsing ignores tabs and newlines inside a URL, so "/<TAB>/host" is "//host".
        if (c == '\t' || c == '\n' || c == '\r')
            continue;
        cleaned.append(c);
    }
    auto url = cleaned.string_view().trim_whitespace();
    while (!url.is_empty() && static_cast<u8>(url[0]) <= 0x20)
        url = url.substring_view(1);
    if (url.length() >= 2 && (url[0] == '/' || url[0] == '\\') && (url[1] == '/' || url[1] == '\\'))
        return true;
    for (size_t i = 0; i < url.length(); ++i) {
        auto c = url[i];
        if (c == '/' || c == '\\' || c == '?' || c == '#')
            return false;
        if (c == ':')
            return !url.substring_view(0, i).equals_ignoring_ascii_case("file"sv);
    }
    return false;
}

bool has_remote_srcset(StringView value)
{
    for (auto candidate : value.split_view(',')) {
        auto url = candidate.trim_whitespace();
        if (auto space = url.find_any_of(" \t\n"sv); space.has_value())
            url = url.substring_view(0, *space);
        if (is_remote_url(url))
            return true;
    }
    return false;
}

bool is_remote_source_attribute(DOM::Element const& element, Utf16FlyString const& name)
{
    auto value = element.get_attribute_value(name);
    if (value.is_empty())
        return false;
    auto utf8 = value.to_utf8();
    return name == "srcset"sv ? has_remote_srcset(utf8) : is_remote_url(utf8);
}

bool is_allowed_srcset(StringView value, bool allow_file_urls)
{
    for (auto candidate : value.split_view(',')) {
        auto url = candidate.trim_whitespace();
        if (auto space = url.find_any_of(" \t\n"sv); space.has_value())
            url = url.substring_view(0, *space);
        if (!is_allowed_url(url, allow_file_urls))
            return false;
    }
    return true;
}

void sanitize_attributes(DOM::Element& element, bool allow_file_urls)
{
    struct Removal {
        Optional<Utf16FlyString> namespace_;
        Utf16FlyString name;
    };
    Vector<Removal> removals;
    element.for_each_attribute([&](DOM::Attr const& attribute) {
        auto const& name = attribute.local_name();
        auto keep = [&] {
            if (attribute.namespace_uri().has_value() || !contains(allowed_attributes, name))
                return false;
            auto value = attribute.value().to_utf8();
            if (contains(url_attributes, name))
                return is_allowed_url(value, allow_file_urls);
            if (name == "srcset"sv)
                return is_allowed_srcset(value, allow_file_urls);
            // The page's own controls have ids that start with "superbird-"; Markdown can't take them over.
            if (name == "id"sv || name == "name"sv)
                return !value.bytes_as_string_view().starts_with("superbird-"sv, CaseSensitivity::CaseInsensitive);
            // Nor can it dress up as them: the toolbar's classes start with "sbmd-".
            if (name == "class"sv)
                return !value.bytes_as_string_view().contains("sbmd-"sv, CaseSensitivity::CaseInsensitive);
            return true;
        }();
        if (!keep)
            removals.append({ attribute.namespace_uri(), name });
    });
    for (auto const& removal : removals)
        element.remove_attribute_ns(removal.namespace_, removal.name);

    // Inputs only show task list checkboxes, which the reader can't change.
    if (element.local_name() == "input"sv) {
        element.set_attribute_value("type"_utf16_fly_string, u"checkbox"_utf16);
        element.set_attribute_value("disabled"_utf16_fly_string, Utf16String {});
    }
}

GC::Ptr<DOM::Node> next_node_skipping_children(DOM::Node& node, DOM::Node const& root)
{
    for (GC::Ptr<DOM::Node> current = node; current && current.ptr() != &root; current = current->parent()) {
        if (auto next = current->next_sibling())
            return next;
    }
    return nullptr;
}

GC::Ptr<DOM::Node> next_node(DOM::Node& node, DOM::Node const& root)
{
    if (auto child = node.first_child())
        return child;
    return next_node_skipping_children(node, root);
}

// An image from the web in a local file is shown as a label instead, so opening the file doesn't tell other sites that
// it was opened (or from where). Outside a link, the label links to the image.
GC::Ref<DOM::Element> remote_image_placeholder(DOM::Element& image)
{
    bool inside_link = false;
    for (auto ancestor = image.parent_element(); ancestor; ancestor = ancestor->parent_element()) {
        if (ancestor->local_name() == "a"sv) {
            inside_link = true;
            break;
        }
    }
    auto& document = image.document();
    auto src = image.get_attribute_value("src"_utf16_fly_string);
    auto src_utf8 = src.to_utf8();
    auto trimmed_src = src_utf8.bytes_as_string_view().trim_whitespace();
    bool is_web_address = trimmed_src.starts_with("http://"sv, CaseSensitivity::CaseInsensitive) || trimmed_src.starts_with("https://"sv, CaseSensitivity::CaseInsensitive);
    // Only a plain web address is linked: a network-path reference like //host/x.png would resolve to a local path.
    bool links_to_image = !inside_link && is_web_address && is_allowed_url(src_utf8, false);
    auto placeholder = MUST(DOM::create_element(document, links_to_image ? "a"_utf16_fly_string : "span"_utf16_fly_string, Namespace::HTML));
    placeholder->set_attribute_value("class"_utf16_fly_string, u"sbmd-remote-image"_utf16);
    if (links_to_image)
        placeholder->set_attribute_value("href"_utf16_fly_string, src);
    if (!src.is_empty())
        placeholder->set_attribute_value("title"_utf16_fly_string, Utf16String::formatted("Image not loaded: {}", src));
    auto alt = image.get_attribute_value("alt"_utf16_fly_string);
    auto label = alt.utf16_view().trim_ascii_whitespace();
    MUST(placeholder->set_text_content(label.is_empty() ? u"Image"_utf16 : Utf16String::formatted("Image: {}", label)));
    return placeholder;
}

// Walks the parsed Markdown and keeps only allowlisted elements and attributes. It loops rather than recursing, so
// deeply nested raw HTML can't run it out of stack. For a local file, it returns how many images and media sources
// from the web it left out.
size_t sanitize(DOM::Node& root, bool allow_file_urls)
{
    bool is_local_file = allow_file_urls;
    size_t remote_media_left_out = 0;
    GC::Ptr<DOM::Node> node = root.first_child();
    while (node) {
        if (is<DOM::Text>(*node)) {
            node = next_node(*node, root);
            continue;
        }

        auto* element = as_if<DOM::Element>(*node);
        bool drop = !element
            || element->namespace_uri() != Namespace::HTML
            || contains(dropped_elements, element->local_name())
            || (element->local_name() == "input"sv && !element->get_attribute_value("type"_utf16_fly_string).equals_ignoring_ascii_case("checkbox"sv));
        if (drop) {
            auto next = next_node_skipping_children(*node, root);
            node->remove();
            node = next;
            continue;
        }

        if (contains(allowed_elements, element->local_name())) {
            sanitize_attributes(*element, allow_file_urls);
            if (is_local_file) {
                auto const& local_name = element->local_name();
                // An image whose own src is on the disk keeps it and only loses web candidates in its srcset.
                if (local_name == "img"sv && is_remote_source_attribute(*element, "srcset"_utf16_fly_string)
                    && !element->get_attribute_value("src"_utf16_fly_string).is_empty() && !is_remote_source_attribute(*element, "src"_utf16_fly_string)) {
                    element->remove_attribute("srcset"_utf16_fly_string);
                    ++remote_media_left_out;
                } else if (local_name == "img"sv
                    && (is_remote_source_attribute(*element, "src"_utf16_fly_string) || is_remote_source_attribute(*element, "srcset"_utf16_fly_string))) {
                    auto placeholder = remote_image_placeholder(*element);
                    auto next = next_node_skipping_children(*element, root);
                    element->parent()->insert_before(placeholder, element);
                    element->remove();
                    ++remote_media_left_out;
                    node = next;
                    continue;
                }
                if (local_name == "video"sv || local_name == "audio"sv || local_name == "source"sv) {
                    bool left_out = false;
                    for (auto name : { "src"_utf16_fly_string, "srcset"_utf16_fly_string, "poster"_utf16_fly_string }) {
                        if (is_remote_source_attribute(*element, name)) {
                            element->remove_attribute(name);
                            left_out = true;
                        }
                    }
                    if (left_out)
                        ++remote_media_left_out;
                }
            }
            node = next_node(*node, root);
            continue;
        }

        // Unwrap: the element goes, its children stay where it was and are looked at next.
        auto first_child = element->first_child();
        auto parent = element->parent();
        while (auto child = element->first_child())
            parent->insert_before(*child, element);
        auto next = first_child ? first_child : next_node_skipping_children(*element, root);
        element->remove();
        node = next;
    }
    return remote_media_left_out;
}

void build_page(DOM::Document& document, String const& markdown, URL::URL const& url)
{
    auto parser = HTML::HTMLParser::create_for_decoded_string(document, Utf16View { page_shell }, HTML::ParserScriptingMode::Disabled, u"UTF-8"sv);
    parser->run(url);

    keep_viewer_style(document, u"superbird-md-style"sv);

    auto preview = document.get_element_by_id(u"superbird-md-preview"sv);
    auto source = document.get_element_by_id(u"superbird-md-source"sv);
    auto name = document.get_element_by_id(u"superbird-md-name"sv);
    auto download = document.get_element_by_id(u"superbird-md-download"sv);
    if (!preview || !source || !name || !download)
        return;

    auto filename = url.basename();
    if (filename.is_empty())
        filename = url.serialize().to_byte_string();
    auto filename_utf16 = Utf16String::from_utf8_with_replacement_character(filename);

    MUST(source->set_text_content(Utf16String::from_utf8(markdown)));
    MUST(name->set_text_content(filename_utf16));
    // A local file is already on disk, so it only gets a download link when it came from the web.
    if (url.scheme() == "file"sv) {
        download->remove();
    } else {
        download->set_attribute_value("href"_utf16_fly_string, Utf16String::from_utf8(url.serialize()));
        download->set_attribute_value("download"_utf16_fly_string, filename_utf16);
    }

    auto markdown_view = markdown.bytes_as_string_view();
    auto html = ::Superbird::Markdown::to_html(std::string_view { markdown_view.characters_without_null_termination(), markdown_view.length() });
    auto html_utf16 = Utf16String::from_utf8_with_replacement_character(StringView { html.data(), html.size() }, Utf16String::WithBOMHandling::No);
    // The Markdown's HTML is parsed into a document of its own that isn't shown, so nothing in it loads or acts (an
    // image starts fetching as soon as it is created in a shown document) until the sanitizer has kept or dropped it.
    // Only what the sanitizer keeps moves into the page.
    auto inert_document = DOM::Document::create_for_fragment_parsing(document.page(), document.relevant_global_event_target());
    inert_document->set_document_type(DOM::Document::Type::HTML);
    inert_document->set_quirks_mode(DOM::QuirksMode::No);
    auto inert_context = MUST(DOM::create_element(inert_document, preview->local_name(), Namespace::HTML));
    auto fragment = HTML::HTMLParser::parse_html_fragment(GC::Ref { *inert_context }, html_utf16, HTML::HTMLParser::AllowDeclarativeShadowRoots::No, HTML::ParserScriptingMode::Inert);
    if (fragment.is_error())
        return;
    auto remote_media_left_out = sanitize(*fragment.value(), url.scheme() == "file"sv);
    MUST(preview->append_child(*fragment.value()));
    if (remote_media_left_out > 0) {
        auto note = MUST(DOM::create_element(document, "p"_utf16_fly_string, Namespace::HTML));
        note->set_attribute_value("class"_utf16_fly_string, u"sbmd-note"_utf16);
        MUST(note->set_text_content(remote_media_left_out == 1
                ? u"1 image or media file from the web wasn't loaded, so opening this file doesn't contact other sites."_utf16
                : Utf16String::formatted("{} images or media files from the web weren't loaded, so opening this file doesn't contact other sites.", remote_media_left_out)));
        preview->insert_before(note, preview->first_child());
    }

    // Name the tab after the first heading, like a README on GitHub, or else after the file.
    Utf16String title = filename_utf16;
    if (auto heading = MUST(preview->query_selector(u"h1"_utf16))) {
        auto text = heading->descendant_text_content();
        if (!text.is_empty())
            title = text;
    }
    MUST(document.set_title(title));
}

}

WebIDL::ExceptionOr<GC::Ref<DOM::Document>> load_markdown_document(HTML::NavigationParams const& navigation_params, MimeSniff::MimeType const& type)
{
    auto document = TRY(DOM::Document::create_and_initialize(DOM::Document::Type::HTML, "text/html"_utf16_fly_string, navigation_params));
    document->set_quirks_mode(DOM::QuirksMode::No);

    // The page keeps the response's policy container, so the server's CSP and referrer policy still govern what the
    // Markdown loads (the page's own style sheet applies whatever the style-src). It runs no scripts, whatever the
    // Markdown holds.
    document->set_active_sandboxing_flag_set(navigation_params.final_sandboxing_flag_set | HTML::SandboxingFlagSet::SandboxedScripts);

    auto url = navigation_params.response->url().value();
    auto process_body = GC::create_function(GC::Heap::the(), GC::captures(document, url, type), [](auto& document, auto& url, auto& mime, ByteBuffer data) {
        // Markdown is UTF-8 unless the response says otherwise (RFC 7763), and a byte order mark wins over both.
        auto fallback = TextCodec::decoder_for("UTF-8"sv);
        if (auto charset = mime.parameters().get("charset"_string); charset.has_value()) {
            if (auto decoder = TextCodec::decoder_for(*charset); decoder.has_value())
                fallback = decoder;
        }
        VERIFY(fallback.has_value());
        auto markdown = TextCodec::decode_to_utf8(data, *fallback).release_value_but_fixme_should_propagate_errors();

        auto build = GC::create_function(GC::Heap::the(), GC::captures(document, url, markdown), [](auto& document, auto& url, auto& markdown) {
            build_page(*document, markdown, url);
        });
        if (document->ready_to_run_scripts())
            build->function()();
        else
            document->set_deferred_parser_start(build);
    });

    auto process_body_error = GC::create_function(GC::Heap::the(), [](JS::Value) {
        dbgln("Superbird: Could not read the body of a Markdown document.");
    });

    auto& realm = document->relevant_settings_object().realm();
    navigation_params.response->body()->fully_read(realm, process_body, process_body_error, GC::Ref { realm.global_object() });

    return document;
}

}
