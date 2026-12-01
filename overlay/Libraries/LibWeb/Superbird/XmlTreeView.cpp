/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <AK/String.h>
#include <AK/StringView.h>
#include <AK/Utf16String.h>
#include <AK/Utf16StringBuilder.h>
#include <AK/Vector.h>
#include <LibURL/URL.h>
#include <LibWeb/DOM/Attr.h>
#include <LibWeb/DOM/CharacterData.h>
#include <LibWeb/DOM/Document.h>
#include <LibWeb/DOM/DocumentFragment.h>
#include <LibWeb/DOM/DocumentType.h>
#include <LibWeb/DOM/Element.h>
#include <LibWeb/DOM/ElementFactory.h>
#include <LibWeb/DOM/ProcessingInstruction.h>
#include <LibWeb/HTML/BrowsingContext.h>
#include <LibWeb/HTML/LocalNavigable.h>
#include <LibWeb/HTML/NavigationParams.h>
#include <LibWeb/HTML/Parser/HTMLParser.h>
#include <LibWeb/Namespace.h>
#include <LibWeb/Superbird/ViewerPage.h>
#include <LibWeb/Superbird/XmlTreeView.h>

namespace Web::Superbird {

namespace {

// A tree past these sizes would take seconds to build and lay out, so the page opens on the raw text instead.
constexpr size_t max_tree_lines = 100'000;
constexpr size_t max_tree_markup_code_units = 16 * MiB;
// The limit above is checked between nodes, and escaping one node's text can grow it several times over, so a source
// past this size isn't written as a tree at all.
constexpr size_t max_tree_source_bytes = 4 * MiB;
// Layout walks the tree recursively, so a document nested deeper than this is shown as text.
constexpr size_t max_tree_depth = 256;
constexpr size_t max_link_length = 2048;

// Parsed with the <html> element as its context, so the head and body land where they belong.
constexpr auto page_shell = u""
                            "<head>"
                            "<meta name=\"color-scheme\" content=\"light dark\">"
                            "<style id=\"superbird-xml-style\">"
                            ":root { --sbx-fg: #1f2328; --sbx-muted: #59636e; --sbx-bg: #ffffff; --sbx-subtle: #f6f8fa; --sbx-border: #d1d9e0;"
                            "  --sbx-link: #0969da; --sbx-tag: #116329; --sbx-attr: #8250df; --sbx-value: #0a3069; }"
                            "@media (prefers-color-scheme: dark) {"
                            "  :root { --sbx-fg: #f0f6fc; --sbx-muted: #9198a1; --sbx-bg: #0d1117; --sbx-subtle: #151b23; --sbx-border: #3d444d;"
                            "    --sbx-link: #4493f8; --sbx-tag: #7ee787; --sbx-attr: #d2a8ff; --sbx-value: #a5d6ff; } }"
                            "html { background: var(--sbx-bg); color: var(--sbx-fg); }"
                            "body { margin: 0; font: 13px/1.6 ui-monospace, SFMono-Regular, Menlo, Consolas, monospace; }"
                            ".sbx-switch { position: absolute; opacity: 0; pointer-events: none; }"
                            ".sbx-bar { position: sticky; top: 0; z-index: 1; display: flex; align-items: center; gap: 12px; padding: 8px 16px;"
                            "  background: var(--sbx-subtle); border-bottom: 1px solid var(--sbx-border);"
                            "  font: 13px/1.5 -apple-system, BlinkMacSystemFont, \"Segoe UI\", \"Noto Sans\", Helvetica, Arial, sans-serif; }"
                            ".sbx-name { flex: 1; min-width: 0; overflow: hidden; text-overflow: ellipsis; white-space: nowrap; font-weight: 600; }"
                            ".sbx-tabs { display: flex; border: 1px solid var(--sbx-border); border-radius: 6px; overflow: hidden; }"
                            ".sbx-tabs label { padding: 3px 12px; cursor: pointer; color: var(--sbx-muted); user-select: none; }"
                            ".sbx-tabs label + label { border-left: 1px solid var(--sbx-border); }"
                            "#superbird-xml-show-tree:checked ~ .sbx-bar label[for=superbird-xml-show-tree],"
                            "#superbird-xml-show-raw:checked ~ .sbx-bar label[for=superbird-xml-show-raw] {"
                            "  background: var(--sbx-bg); color: var(--sbx-fg); font-weight: 600; }"
                            ".sbx-download { color: var(--sbx-link); text-decoration: none; padding: 3px 4px; }"
                            ".sbx-download:hover { text-decoration: underline; }"
                            "main > section { display: none; padding: 12px 16px 48px; }"
                            "#superbird-xml-show-tree:checked ~ main #superbird-xml-tree,"
                            "#superbird-xml-show-raw:checked ~ main #superbird-xml-raw { display: block; }"
                            "main pre { margin: 0; white-space: pre-wrap; word-wrap: break-word; }"
                            ".sbx-note { margin: 0 0 12px; color: var(--sbx-muted); font-family: -apple-system, BlinkMacSystemFont, \"Segoe UI\", sans-serif; }"
                            ".xml-line { padding-left: 14px; white-space: pre-wrap; word-wrap: break-word; }"
                            ".xml-node > summary { display: block; cursor: pointer; padding-left: 14px; text-indent: -14px; white-space: pre-wrap; word-wrap: break-word; }"
                            ".xml-node > summary::before { content: \"\\25BE\"; display: inline-block; width: 14px; text-indent: 0; color: var(--sbx-muted); }"
                            ".xml-node:not([open]) > summary::before { content: \"\\25B8\"; }"
                            ".xml-node[open] > summary .xml-fold { display: none; }"
                            ".xml-children { margin-left: 5px; padding-left: 14px; border-left: 1px dotted var(--sbx-border); }"
                            ".xml-tag { color: var(--sbx-tag); }"
                            ".xml-attr { color: var(--sbx-attr); }"
                            ".xml-value { color: var(--sbx-value); }"
                            "a.xml-value, a.xml-text { color: var(--sbx-link); text-decoration: none; }"
                            "a.xml-value:hover, a.xml-text:hover { text-decoration: underline; }"
                            ".xml-comment, .xml-other, .xml-fold { color: var(--sbx-muted); }"
                            "</style>"
                            "</head><body>"
                            "<input type=\"radio\" class=\"sbx-switch\" name=\"superbird-xml-view\" id=\"superbird-xml-show-tree\">"
                            "<input type=\"radio\" class=\"sbx-switch\" name=\"superbird-xml-view\" id=\"superbird-xml-show-raw\">"
                            "<div class=\"sbx-bar\">"
                            "<span class=\"sbx-name\" id=\"superbird-xml-name\"></span>"
                            "<span class=\"sbx-tabs\">"
                            "<label for=\"superbird-xml-show-tree\">Tree</label>"
                            "<label for=\"superbird-xml-show-raw\">Raw</label>"
                            "</span>"
                            "<a class=\"sbx-download\" id=\"superbird-xml-download\" download>Download</a>"
                            "</div>"
                            "<main>"
                            "<section id=\"superbird-xml-tree\"></section>"
                            "<section id=\"superbird-xml-raw\"><pre id=\"superbird-xml-raw-text\"></pre></section>"
                            "</main>"
                            "</body>"sv;

enum class TreeFailure {
    None,
    TooLarge,
    TooDeep,
};

class TreeWriter {
public:
    TreeFailure write(DOM::Document const& document)
    {
        struct Frame {
            DOM::Node const* next_child;
            DOM::Element const* element;
        };
        Vector<Frame> stack;
        stack.append({ document.first_child(), nullptr });

        while (!stack.is_empty()) {
            if (m_lines > max_tree_lines || m_builder.length_in_code_units() > max_tree_markup_code_units)
                return TreeFailure::TooLarge;

            auto& top = stack.last();
            auto const* node = top.next_child;
            if (!node) {
                if (top.element) {
                    m_builder.append(u"</div><div class=\"xml-line\">"sv);
                    write_end_tag(*top.element);
                    m_builder.append(u"</div></details>"sv);
                    ++m_lines;
                }
                stack.take_last();
                continue;
            }
            top.next_child = node->next_sibling();

            if (node->is_element()) {
                auto const& element = static_cast<DOM::Element const&>(*node);
                auto shape = shape_of(element);
                if (shape.is_empty) {
                    m_builder.append(u"<div class=\"xml-line\">"sv);
                    write_start_tag(element, true);
                    m_builder.append(u"</div>"sv);
                    ++m_lines;
                } else if (shape.only_text) {
                    m_builder.append(u"<div class=\"xml-line\">"sv);
                    write_start_tag(element, false);
                    write_text(shape.only_text->data().utf16_view().trim_ascii_whitespace(), u"xml-text"sv);
                    write_end_tag(element);
                    m_builder.append(u"</div>"sv);
                    ++m_lines;
                } else {
                    if (stack.size() > max_tree_depth)
                        return TreeFailure::TooDeep;
                    m_builder.append(u"<details open class=\"xml-node\"><summary>"sv);
                    write_start_tag(element, false);
                    m_builder.append(u"<span class=\"xml-fold\">\u2026"sv);
                    write_end_tag(element);
                    m_builder.append(u"</span></summary><div class=\"xml-children\">"sv);
                    ++m_lines;
                    stack.append({ element.first_child(), &element });
                }
                continue;
            }

            write_leaf(*node);
        }
        return TreeFailure::None;
    }

    Utf16String to_string() { return m_builder.to_string(); }

private:
    struct Shape {
        bool is_empty { true };
        // Set when the element's one child is text, which then shares the element's line.
        DOM::CharacterData const* only_text { nullptr };
    };

    static bool is_blank_text(DOM::Node const& node)
    {
        return node.type() == DOM::NodeType::TEXT_NODE && static_cast<DOM::CharacterData const&>(node).data().utf16_view().is_ascii_whitespace();
    }

    static Shape shape_of(DOM::Element const& element)
    {
        Shape shape;
        size_t shown_children = 0;
        DOM::Node const* last_shown = nullptr;
        for (auto const* child = element.first_child(); child; child = child->next_sibling()) {
            if (is_blank_text(*child))
                continue;
            if (++shown_children > 1)
                break;
            last_shown = child;
        }
        shape.is_empty = shown_children == 0;
        if (shown_children == 1 && last_shown->type() == DOM::NodeType::TEXT_NODE)
            shape.only_text = static_cast<DOM::CharacterData const*>(last_shown);
        return shape;
    }

    static bool is_web_link(Utf16View text)
    {
        if (text.length_in_code_units() > max_link_length)
            return false;
        if (!text.starts_with("http://"sv) && !text.starts_with("https://"sv))
            return false;
        for (size_t i = 0; i < text.length_in_code_units(); ++i) {
            auto code_unit = text.code_unit_at(i);
            if (code_unit <= ' ' || code_unit == 0x7f)
                return false;
        }
        return true;
    }

    void append_escaped(Utf16View text)
    {
        m_builder.append(text.escape_html_entities());
    }

    // A value that is a whole web address becomes a link. It opens without a referrer, like links in the JSON viewer.
    void write_text(Utf16View text, Utf16View css_class)
    {
        if (is_web_link(text)) {
            m_builder.append(u"<a class=\""sv);
            m_builder.append(css_class);
            m_builder.append(u"\" rel=\"noreferrer\" href=\""sv);
            append_escaped(text);
            m_builder.append(u"\">"sv);
            append_escaped(text);
            m_builder.append(u"</a>"sv);
            return;
        }
        m_builder.append(u"<span class=\""sv);
        m_builder.append(css_class);
        m_builder.append(u"\">"sv);
        append_escaped(text);
        m_builder.append(u"</span>"sv);
    }

    void write_start_tag(DOM::Element const& element, bool self_closing)
    {
        m_builder.append(u"<span class=\"xml-tag\">&lt;"sv);
        append_escaped(element.qualified_name().view());
        m_builder.append(u"</span>"sv);
        element.for_each_attribute([&](DOM::Attr const& attribute) {
            m_builder.append(u" <span class=\"xml-attr\">"sv);
            append_escaped(attribute.name().view());
            m_builder.append(u"</span><span class=\"xml-tag\">=\"</span>"sv);
            auto value = attribute.value();
            write_text(value.utf16_view(), u"xml-value"sv);
            m_builder.append(u"<span class=\"xml-tag\">\"</span>"sv);
        });
        m_builder.append(self_closing ? u"<span class=\"xml-tag\">/&gt;</span>"sv : u"<span class=\"xml-tag\">&gt;</span>"sv);
    }

    void write_end_tag(DOM::Element const& element)
    {
        m_builder.append(u"<span class=\"xml-tag\">&lt;/"sv);
        append_escaped(element.qualified_name().view());
        m_builder.append(u"&gt;</span>"sv);
    }

    void write_leaf(DOM::Node const& node)
    {
        switch (node.type()) {
        case DOM::NodeType::TEXT_NODE: {
            auto text = static_cast<DOM::CharacterData const&>(node).data().utf16_view().trim_ascii_whitespace();
            if (text.is_empty())
                return;
            m_builder.append(u"<div class=\"xml-line\">"sv);
            write_text(text, u"xml-text"sv);
            break;
        }
        case DOM::NodeType::CDATA_SECTION_NODE:
            m_builder.append(u"<div class=\"xml-line\"><span class=\"xml-other\">&lt;![CDATA[</span>"sv);
            append_escaped(static_cast<DOM::CharacterData const&>(node).data().utf16_view());
            m_builder.append(u"<span class=\"xml-other\">]]&gt;</span>"sv);
            break;
        case DOM::NodeType::COMMENT_NODE:
            m_builder.append(u"<div class=\"xml-line xml-comment\">&lt;!--"sv);
            append_escaped(static_cast<DOM::CharacterData const&>(node).data().utf16_view());
            m_builder.append(u"--&gt;"sv);
            break;
        case DOM::NodeType::PROCESSING_INSTRUCTION_NODE: {
            auto const& instruction = static_cast<DOM::ProcessingInstruction const&>(node);
            m_builder.append(u"<div class=\"xml-line xml-other\">&lt;?"sv);
            append_escaped(instruction.target().view());
            if (!instruction.data().is_empty()) {
                m_builder.append(u" "sv);
                append_escaped(instruction.data().utf16_view());
            }
            m_builder.append(u"?&gt;"sv);
            break;
        }
        case DOM::NodeType::DOCUMENT_TYPE_NODE: {
            auto const& doctype = static_cast<DOM::DocumentType const&>(node);
            m_builder.append(u"<div class=\"xml-line xml-other\">&lt;!DOCTYPE "sv);
            append_escaped(doctype.name().view());
            if (!doctype.public_id().is_empty()) {
                m_builder.append(u" PUBLIC &quot;"sv);
                append_escaped(doctype.public_id().utf16_view());
                m_builder.append(u"&quot; &quot;"sv);
                append_escaped(doctype.system_id().utf16_view());
                m_builder.append(u"&quot;"sv);
            } else if (!doctype.system_id().is_empty()) {
                m_builder.append(u" SYSTEM &quot;"sv);
                append_escaped(doctype.system_id().utf16_view());
                m_builder.append(u"&quot;"sv);
            }
            m_builder.append(u"&gt;"sv);
            break;
        }
        default:
            return;
        }
        m_builder.append(u"</div>"sv);
        ++m_lines;
    }

    Utf16StringBuilder m_builder;
    size_t m_lines { 0 };
};

void add_note(DOM::Document& document, DOM::Element& section, Utf16View text)
{
    auto note = MUST(DOM::create_element(document, "p"_utf16_fly_string, Namespace::HTML));
    note->set_attribute_value("class"_utf16_fly_string, u"sbx-note"_utf16);
    MUST(note->set_text_content(Utf16String::from_utf16(text)));
    section.insert_before(note, section.first_child());
}

}

bool may_show_xml_tree(HTML::NavigationParams const& navigation_params, StringView mime_essence)
{
    if (!navigation_params.navigable || !navigation_params.navigable->is_top_level_traversable())
        return false;
    return mime_essence != "image/svg+xml"sv && mime_essence != "application/xhtml+xml"sv;
}

void show_xml_tree_if_unstyled(DOM::Document& document, String const& source, URL::URL const& url)
{
    auto root = document.document_element();
    if (!root)
        return;
    auto const& root_namespace = root->namespace_uri();
    if (root_namespace == Namespace::HTML || root_namespace == Namespace::SVG || root_namespace == Namespace::MathML)
        return;

    // The tree is written from the parsed document before the page replaces it.
    TreeFailure failure = TreeFailure::TooLarge;
    Utf16String tree_markup;
    if (source.bytes().size() <= max_tree_source_bytes) {
        TreeWriter writer;
        failure = writer.write(document);
        if (failure == TreeFailure::None)
            tree_markup = writer.to_string();
    }

    document.remove_all_children();
    auto html = MUST(DOM::create_element(document, "html"_utf16_fly_string, Namespace::HTML));
    MUST(document.append_child(html));
    auto shell = HTML::HTMLParser::parse_html_fragment(GC::Ref { *html }, Utf16View { page_shell }, HTML::HTMLParser::AllowDeclarativeShadowRoots::No, HTML::ParserScriptingMode::Inert);
    if (shell.is_error())
        return;
    MUST(html->append_child(*shell.value()));

    keep_viewer_style(document, u"superbird-xml-style"sv);

    auto tree = document.get_element_by_id(u"superbird-xml-tree"sv);
    auto raw_section = document.get_element_by_id(u"superbird-xml-raw"sv);
    auto raw = document.get_element_by_id(u"superbird-xml-raw-text"sv);
    auto name = document.get_element_by_id(u"superbird-xml-name"sv);
    auto download = document.get_element_by_id(u"superbird-xml-download"sv);
    if (!tree || !raw_section || !raw || !name || !download)
        return;

    auto filename = url.basename();
    if (filename.is_empty())
        filename = url.serialized_host();
    if (filename.is_empty())
        filename = "XML"sv;
    auto filename_utf16 = Utf16String::from_utf8_with_replacement_character(filename);
    MUST(name->set_text_content(filename_utf16));
    MUST(document.set_title(filename_utf16));
    MUST(raw->set_text_content(Utf16String::from_utf8(source)));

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

    if (failure != TreeFailure::None) {
        auto message = failure == TreeFailure::TooDeep
            ? u"This XML nests too deeply to lay out as a tree, so it's shown as it came."sv
            : u"This XML is too big to lay out as a tree, so it's shown as it came."sv;
        add_note(document, *tree, message);
        add_note(document, *raw_section, message);
        select(u"superbird-xml-show-raw"sv);
        return;
    }

    // Every piece of text in the tree was escaped when it was written, so it goes in as it is.
    auto fragment = HTML::HTMLParser::parse_html_fragment(GC::Ref { *tree }, tree_markup, HTML::HTMLParser::AllowDeclarativeShadowRoots::No, HTML::ParserScriptingMode::Inert);
    if (fragment.is_error()) {
        select(u"superbird-xml-show-raw"sv);
        return;
    }
    add_note(document, *tree, u"This XML file doesn't say how to show it, so it's shown as a tree."sv);
    MUST(tree->append_child(*fragment.value()));
    select(u"superbird-xml-show-tree"sv);
}

}
