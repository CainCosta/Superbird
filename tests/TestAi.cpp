/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/BrowserTheme.h>
#include <UI/Qt/Superbird/Modules/AI/Core/DevLog.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageAudit.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>
#include <UI/Qt/Superbird/Modules/AI/Core/McpSession.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageInspect.h>
#include <UI/Qt/Superbird/Modules/AI/Core/PageSnapshot.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteSuggestions.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Skills.h>
#include <UI/Qt/Superbird/Modules/AI/Core/ThemeOptions.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Tools.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Wire.h>

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>

using namespace Superbird::Ai;

#define EXPECT(cond)                                                               \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL at %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                          \
        }                                                                          \
    } while (0)

// SUPE-3: private windows, built-in pages and local files are never reachable; only web pages, the blank page and the
// new tab page are.
static void test_addresses()
{
    EXPECT(is_address_available("https://example.com/a?b=c"));
    EXPECT(is_address_available("HTTP://localhost:8080/"));
    EXPECT(is_address_available("about:blank"));
    EXPECT(is_address_available("about:newtab"));
    EXPECT(is_address_available("about:newtab?x=1"));

    EXPECT(!is_address_available("about:settings"));
    EXPECT(!is_address_available("about:settings#superbird"));
    EXPECT(!is_address_available("about:passwords"));
    EXPECT(!is_address_available("about:blankness"));
    EXPECT(!is_address_available("file:///Users/someone/secrets.txt"));
    EXPECT(!is_address_available("FILE:///etc/hosts"));
    EXPECT(!is_address_available("javascript:alert(1)"));
    EXPECT(!is_address_available("data:text/html,<p>hi</p>"));
    EXPECT(!is_address_available("blob:https://example.com/1234"));
    EXPECT(!is_address_available("view-source:https://example.com/"));
    EXPECT(!is_address_available(" https://example.com/"));
    EXPECT(!is_address_available(""));
}

static void test_normalize_address()
{
    EXPECT(normalize_address("example.com/page") == "https://example.com/page");
    EXPECT(normalize_address("  https://example.com  ") == "https://example.com");
    EXPECT(normalize_address("localhost:3000/x") == "https://localhost:3000/x");
    EXPECT(normalize_address("about:blank") == "about:blank");
    EXPECT(!normalize_address("about:settings").has_value());
    EXPECT(!normalize_address("file:///etc/hosts").has_value());
    EXPECT(!normalize_address("javascript:alert(1)").has_value());
    EXPECT(!normalize_address("").has_value());
}

static void test_tab_availability()
{
    EXPECT(!why_tab_is_not_available({ false, "https://example.com/" }).has_value());
    // A private window's tab answers as a tab that does not exist.
    EXPECT(why_tab_is_not_available({ true, "https://example.com/" }) == TAB_NOT_AVAILABLE);
    EXPECT(why_tab_is_not_available({ false, "about:settings" }) == TAB_NOT_AVAILABLE);
    EXPECT(why_tab_is_not_available({ false, "file:///tmp/a.html" }) == TAB_NOT_AVAILABLE);
}

static void test_approvals()
{
    ApprovedApps apps;
    EXPECT(!apps.is_approved("/Applications/Claude.app/Contents/MacOS/Claude"));
    apps.approve("/Applications/Claude.app/Contents/MacOS/Claude", "Claude", 1000);
    EXPECT(apps.is_approved("/Applications/Claude.app/Contents/MacOS/Claude"));
    // Another program with the same name does not inherit the approval.
    EXPECT(!apps.is_approved("/tmp/Claude"));

    auto restored = ApprovedApps::from_json(apps.to_json());
    EXPECT(restored.apps() == apps.apps());
    EXPECT(restored.apps().size() == 1);
    EXPECT(restored.apps()[0].name == "Claude");

    EXPECT(restored.note_use("/Applications/Claude.app/Contents/MacOS/Claude", 1000 + 120));
    EXPECT(!restored.note_use("/Applications/Claude.app/Contents/MacOS/Claude", 1000 + 130));
    EXPECT(restored.apps()[0].last_used_at == 1120);

    EXPECT(restored.remove("/Applications/Claude.app/Contents/MacOS/Claude"));
    EXPECT(!restored.is_approved("/Applications/Claude.app/Contents/MacOS/Claude"));
    EXPECT(!restored.remove("/Applications/Claude.app/Contents/MacOS/Claude"));

    EXPECT(ApprovedApps::from_json("not json").apps().empty());
    EXPECT(ApprovedApps::from_json("{\"apps\":[{\"id\":\"\",\"name\":\"x\"},{\"name\":\"y\"},{\"id\":\"a\",\"name\":\"b\"}]}").apps().size() == 1);
}

static void test_json()
{
    auto parsed = Json::parse("{\"a\":[1,2.5,\"x\\n\\u00e9\\ud83d\\ude00\"],\"b\":{\"c\":null,\"d\":true}}");
    EXPECT(parsed.has_value());
    auto const* a = parsed->find("a");
    EXPECT(a && a->is_array() && a->items().size() == 3);
    EXPECT(a->items()[0].as_integer() == 1);
    EXPECT(a->items()[1].as_number() == 2.5);
    EXPECT(a->items()[2].as_string() == "x\n\xC3\xA9\xF0\x9F\x98\x80");
    EXPECT(parsed->find("b")->boolean_at("d") == true);
    EXPECT(Json::parse(parsed->serialize())->serialize() == parsed->serialize());

    EXPECT(!Json::parse("{\"a\":1} trailing").has_value());
    EXPECT(!Json::parse("{\"a\":}").has_value());
    EXPECT(!Json::parse("\"\\ud83d\"").has_value());
    EXPECT(!Json::parse(std::string(200, '[')).has_value());
}

// SUPE-3: 17 tools in three groups, and no tool that runs JavaScript an AI wrote on a page without the person, since
// page script can read password fields. SUPE-4 adds the 11 site tools, whose only code is a script the person allows
// to be saved or one tried on a page with no password field.
static void test_tool_catalog()
{
    auto const& specs = tool_specs();
    EXPECT(specs.size() == 52);

    std::vector<std::string_view> read, tabs, act, site_read, site;
    for (auto const& spec : specs) {
        (spec.group == ToolGroup::Read ? read : spec.group == ToolGroup::Tabs ? tabs
                : spec.group == ToolGroup::SiteRead                          ? site_read
                : spec.group == ToolGroup::Site                              ? site
                                                                             : act)
            .push_back(spec.name);
    }
    EXPECT((site_read == std::vector<std::string_view> { "list_customizations", "get_customization", "inspect_page", "computed_style", "check_scope", "site_guide" }));
    EXPECT((site == std::vector<std::string_view> { "try_theme", "try_script", "end_try", "save_theme", "save_script", "offer_theme_options", "set_enabled" }));
    EXPECT((read == std::vector<std::string_view> { "list_tabs", "read_page", "page_text", "screenshot", "find_text", "console_logs", "network_log", "cookies", "storage", "get_html", "layout", "accessibility_audit", "survey_site", "list_downloads", "browser_theme", "debugger_state", "get_scope", "performance_stats", "wait_for" }));
    EXPECT((tabs == std::vector<std::string_view> { "open_tab", "show_ai_workspace", "select_tab", "close_tab", "navigate" }));
    EXPECT((act == std::vector<std::string_view> { "click", "click_at", "drag", "type", "press_key", "select_option", "hover", "scroll", "keyboard_nav_audit", "set_breakpoint", "step", "resume", "detach_debugger", "evaluate", "handle_dialog" }));

    // Caio, 2026-12-02: evaluate is the one tool that runs an AI's JavaScript in a page, and it is not read-only.
    for (auto const& spec : specs) {
        EXPECT(spec.name.find("script") == std::string_view::npos || spec.name == "try_script" || spec.name == "save_script");
        EXPECT(spec.name.find("eval") == std::string_view::npos || spec.name == "evaluate");
        EXPECT(spec.name.find("execute") == std::string_view::npos);
    }
    // NB: Held in a variable: the range of a for loop does not keep the temporary it was read from alive before C++23.
    auto const tools_json = tool_list_json();
    for (auto const& tool : tools_json.find("tools")->items()) {
        if (tool.string_at("name") == "evaluate" || tool.string_at("name") == "drag")
            EXPECT(!tool.find("annotations")->find("readOnlyHint")->as_boolean());
        if (tool.string_at("name") == "network_log" || tool.string_at("name") == "check_scope")
            EXPECT(tool.find("annotations")->find("readOnlyHint")->as_boolean());
        if (tool.string_at("name") == "check_scope")
            EXPECT(tool.find("inputSchema")->find("properties")->find("urls")->find("items")->string_at("type") == "string");
    }
    EXPECT(validate_arguments(*find_tool("check_scope"), *Json::parse(R"({"source":"x","urls":["https://a.example/"]})")) == std::nullopt);
    EXPECT(validate_arguments(*find_tool("check_scope"), *Json::parse(R"({"source":"x","urls":[1]})")).has_value());

    auto list = tool_list_json();
    EXPECT(list.find("tools")->items().size() == tool_specs().size());
    auto const* click = &list.find("tools")->items()[0];
    for (auto const& tool : list.find("tools")->items()) {
        if (tool.string_at("name") == "click")
            click = &tool;
    }
    EXPECT(click->string_at("name") == "click");
    EXPECT(click->find("inputSchema")->find("required")->items()[0].as_string() == "ref");
}

static std::vector<std::string> send_message(McpSession& session, std::string_view message)
{
    std::vector<std::string> replies;
    session.handle_message(message, [&](std::string reply) { replies.push_back(std::move(reply)); });
    return replies;
}
static std::vector<std::string> send_message_to(McpSession& session, std::string_view message) { return send_message(session, message); }

static std::string read_file(std::string const& path)
{
    std::ifstream file(path);
    std::stringstream text;
    text << file.rdbuf();
    return text.str();
}

// SUPE-4 goal 5: the two skills are Agent Skills files, ship in Superbird, and reach an AI three ways: the connection's
// instructions name them, site_guide returns their text (the way Codex reads them, since it reads tools but not
// prompts), and they are MCP prompts.
static void test_skills()
{
    for (auto const& skill : skills()) {
        auto file = read_file(std::string(SKILLS_DIR) + "/" + std::string(skill.name) + ".SKILL.md");
        EXPECT(!file.empty());
        EXPECT(file == skill.markdown);
        EXPECT(file.starts_with("---\nname: " + std::string(skill.name) + "\ndescription: "));
    }
    EXPECT(skills().size() == 2);
    EXPECT(find_skill("make-a-theme") && find_skill("make-a-script") && !find_skill("make-a-banana"));

    EXPECT(site_guide_text("make_a_theme") == std::string(find_skill("make-a-theme")->markdown));
    EXPECT(site_guide_text("make-a-script") == std::string(find_skill("make-a-script")->markdown));
    EXPECT(site_guide_text("") == std::string(site_overview()));
    EXPECT(site_guide_text("nonsense").empty());
    // The skill says scripts save without asking, like themes, which is what the connection does (Caio, 2026-12-02).
    EXPECT(std::string(find_skill("make-a-script")->markdown).find("approve each save") == std::string::npos);
    EXPECT(std::string(find_skill("make-a-script")->markdown).find("It saves without asking") != std::string::npos);
}

static void test_prompts_and_instructions()
{
    class NoBackend final : public McpBackend {
    public:
        virtual void call_tool(std::string_view, Json const&, std::function<void(ToolResult)>) override { EXPECT(false); }
    } backend;
    McpSession session(backend);

    auto init = *Json::parse(send_message_to(session, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{}}")[0]);
    EXPECT(init.find("result")->find("capabilities")->find("prompts") != nullptr);
    auto instructions = *init.find("result")->string_at("instructions");
    EXPECT(instructions.find("make-a-theme") != std::string::npos);
    EXPECT(instructions.find("make-a-script") != std::string::npos);
    EXPECT(instructions.find("site_guide") != std::string::npos);
    // Caio, 2026-12-02: an AI tells work on the tab in front from an errand it does in the AI workspace.
    EXPECT(instructions.find("## Where to work") != std::string::npos);
    EXPECT(instructions.find("AI workspace") != std::string::npos);
    EXPECT(instructions.find("Never take the person's current tab") != std::string::npos);

    auto list = *Json::parse(send_message_to(session, "{\"jsonrpc\":\"2.0\",\"id\":2,\"method\":\"prompts/list\"}")[0]);
    auto const& prompts = list.find("result")->find("prompts")->items();
    EXPECT(prompts.size() == 2);
    EXPECT(prompts[0].string_at("name") == "make-a-theme");
    EXPECT(prompts[1].string_at("name") == "make-a-script");

    auto got = *Json::parse(send_message_to(session, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"prompts/get\",\"params\":{\"name\":\"make-a-theme\",\"arguments\":{\"request\":\"dark mode for example.com\"}}}")[0]);
    auto text = *got.find("result")->find("messages")->items()[0].find("content")->string_at("text");
    EXPECT(text.starts_with(std::string(find_skill("make-a-theme")->markdown)));
    EXPECT(text.ends_with("The person asks: dark mode for example.com"));
    EXPECT(Json::parse(send_message_to(session, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"prompts/get\",\"params\":{\"name\":\"nope\"}}")[0])->find("error") != nullptr);
}

// SUPE-4 goal 5: an AI looks at a page's real elements and the style the page declares to write a theme, and never sees
// what a password or any other field holds.
static constexpr char const* LOGIN_PAGE = R"HTML(<html><head><title>Sign in</title>
<style>
/* the page's own look */
body { background: #fff; color: #222 }
.card > h1.title { font-size: 2rem; color: #123456; }
a:hover { color: red }
@media (max-width: 600px) { .card { padding: 4px; margin: 0 } }
@font-face { font-family: X; src: url(x.woff) }
</style></head>
<body class="app"><div id="main" class="card wide"><h1 class="title">Welcome back</h1>
<form action="/login"><input type="text" name="user" value="alice@example.com" placeholder="Email">
<input type="password" name="pw" value="hunter2-secret"><button type="submit" style="color: blue; margin: 1px">Sign in</button></form>
<p>Terms apply.</p></div><script>var x = "script text";</script></body></html>)HTML";

static bool is_valid_utf8(std::string const& text)
{
    size_t at = 0;
    while (at < text.size()) {
        auto lead = static_cast<unsigned char>(text[at]);
        size_t length = lead < 0x80 ? 1 : (lead >> 5) == 0x6 ? 2 : (lead >> 4) == 0xE ? 3 : (lead >> 3) == 0x1E ? 4 : 0;
        if (length == 0 || at + length > text.size())
            return false;
        for (size_t i = 1; i < length; ++i) {
            if ((static_cast<unsigned char>(text[at + i]) & 0xC0) != 0x80)
                return false;
        }
        at += length;
    }
    return true;
}

// Long text in other languages is cut for the outline; the cut must not split a character.
static void test_page_inspector_cuts_on_characters()
{
    for (auto const* lead : { "", "a" }) {
        std::string words = lead;
        for (int i = 0; i < 100; ++i)
            words += "é";
        PageInspector inspector("<html><body><p>" + words + "</p></body></html>");
        auto outline = inspector.outline("", 2);
        EXPECT(outline.error.empty());
        EXPECT(outline.text.find("...") != std::string::npos);
        EXPECT(is_valid_utf8(outline.text));
    }
}

static void test_page_inspector()
{
    PageInspector inspector(LOGIN_PAGE);

    auto outline = inspector.outline("", 4);
    EXPECT(outline.error.empty());
    EXPECT(outline.text.find("body.app") == 0);
    EXPECT(outline.text.find("  div#main.card.wide") != std::string::npos);
    EXPECT(outline.text.find("h1.title \"Welcome back\"") != std::string::npos);
    EXPECT(outline.text.find("input type=\"text\" name=\"user\" placeholder=\"Email\"") != std::string::npos);
    EXPECT(outline.text.find("input#") == std::string::npos);
    EXPECT(outline.text.find("input [password field]") != std::string::npos);
    // What fields hold, and script text, never appear.
    EXPECT(outline.text.find("hunter2") == std::string::npos);
    EXPECT(outline.text.find("alice@example.com") == std::string::npos);
    EXPECT(outline.text.find("script text") == std::string::npos);

    // Depth limits the outline and says how much is left inside.
    auto shallow = inspector.outline("#main", 1);
    EXPECT(shallow.text == "div#main.card.wide\n  (3 more inside)\n");

    EXPECT(inspector.outline("form > button[type=submit]", 1).text.find("button type=\"submit\" \"Sign in\"") == 0);
    EXPECT(inspector.outline("h1 + form", 1).text.find("form") == 0);
    EXPECT(inspector.outline(".nothing", 1).error == "Nothing on the page matches .nothing.");
    EXPECT(!inspector.outline("a:hover", 1).error.empty());
    EXPECT(!inspector.outline("div >", 1).error.empty());

    auto heading = inspector.declared_style("h1", "");
    EXPECT(heading.error.empty());
    EXPECT(heading.text.find(".card > h1.title {\n  font-size: 2rem;\n  color: #123456;\n}") != std::string::npos);
    EXPECT(heading.text.find("a:hover") == std::string::npos);

    auto card = inspector.declared_style("#main", "padding");
    EXPECT(card.text.find("(max-width: 600px): .card {\n  padding: 4px;\n}") != std::string::npos);
    EXPECT(card.text.find("margin") == std::string::npos);

    auto button = inspector.declared_style("button", "color");
    EXPECT(button.text.find("style attribute {\n  color: blue;\n}") != std::string::npos);
    EXPECT(button.text.find("margin: 1px") == std::string::npos);

    EXPECT(inspector.declared_style("body", "").text.find("body {\n  background: #fff;\n  color: #222;\n}") != std::string::npos);
    EXPECT(inspector.declared_style("input[type=password]", "").error == "That is a password field. Password fields are off limits to AI.");
    EXPECT(inspector.declared_style("p", "color").text.find("No rule in the page's own style elements") != std::string::npos);
}

static void test_site_argument_validation()
{
    EXPECT(validate_arguments(*find_tool("save_script"), Json::object()) == "Missing argument \"source\".");
    EXPECT(!validate_arguments(*find_tool("save_theme"), *Json::parse("{\"source\":\"x\",\"id\":3}")).has_value());
    EXPECT(validate_arguments(*find_tool("save_theme"), *Json::parse("{\"source\":\"x\",\"id\":\"3\"}")) == "Argument \"id\" must be a integer.");
    EXPECT(validate_arguments(*find_tool("set_enabled"), *Json::parse("{\"id\":3}")) == "Missing argument \"enabled\".");
    EXPECT(validate_arguments(*find_tool("computed_style"), Json::object()) == "Missing argument \"selector\".");
    EXPECT(validate_arguments(*find_tool("list_customizations"), *Json::parse("{\"kind\":\"banana\"}")).has_value());
    EXPECT(!validate_arguments(*find_tool("end_try"), Json::object()).has_value());
    // Nothing deletes: set_enabled is the strongest thing an AI can do to an item that exists.
    for (auto const& spec : tool_specs())
        EXPECT(spec.name.find("delete") == std::string_view::npos && spec.name.find("remove") == std::string_view::npos);
}

static void test_argument_validation()
{
    auto const& type_tool = *find_tool("type");
    auto good = *Json::parse("{\"ref\":\"e4\",\"text\":\"hi\",\"clear\":true}");
    EXPECT(!validate_arguments(type_tool, good).has_value());
    EXPECT(validate_arguments(type_tool, *Json::parse("{\"text\":\"hi\"}")) == "Missing argument \"ref\".");
    EXPECT(validate_arguments(type_tool, *Json::parse("{\"ref\":\"e4\",\"text\":5}")) == "Argument \"text\" must be a string.");
    EXPECT(validate_arguments(*find_tool("navigate"), *Json::parse("{\"action\":\"teleport\"}")).has_value());
    EXPECT(!validate_arguments(*find_tool("navigate"), *Json::parse("{\"action\":\"back\"}")).has_value());
    EXPECT(!validate_arguments(*find_tool("list_tabs"), Json::object()).has_value());
}

class RecordingBackend final : public McpBackend {
public:
    virtual void call_tool(std::string_view name, Json const& arguments, std::function<void(ToolResult)> done) override
    {
        calls.push_back(std::string(name) + " " + arguments.serialize());
        done(ToolResult::text("done"));
    }
    std::vector<std::string> calls;
};


static void test_session()
{
    RecordingBackend backend;
    McpSession session(backend);

    auto init = send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":1,\"method\":\"initialize\",\"params\":{\"protocolVersion\":\"2024-11-05\"}}");
    EXPECT(init.size() == 1);
    auto init_json = *Json::parse(init[0]);
    EXPECT(init_json.integer_at("id") == 1);
    EXPECT(init_json.find("result")->string_at("protocolVersion") == "2024-11-05");
    EXPECT(init_json.find("result")->find("serverInfo")->string_at("name") == "superbird");

    EXPECT(send_message(session, "{\"jsonrpc\":\"2.0\",\"method\":\"notifications/initialized\"}").empty());

    auto list = *Json::parse(send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":\"a\",\"method\":\"tools/list\"}")[0]);
    EXPECT(list.string_at("id") == "a");
    EXPECT(list.find("result")->find("tools")->items().size() == tool_specs().size());

    auto call = *Json::parse(send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":3,\"method\":\"tools/call\",\"params\":{\"name\":\"click\",\"arguments\":{\"ref\":\"e9\"}}}")[0]);
    EXPECT(backend.calls.size() == 1);
    EXPECT(backend.calls[0] == "click {\"ref\":\"e9\"}");
    EXPECT(call.find("result")->boolean_at("isError") == false);
    EXPECT(call.find("result")->find("content")->items()[0].string_at("text") == "done");

    // A call that does not fit the schema never reaches the browser.
    auto bad = *Json::parse(send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":4,\"method\":\"tools/call\",\"params\":{\"name\":\"click\",\"arguments\":{}}}")[0]);
    EXPECT(backend.calls.size() == 1);
    EXPECT(bad.find("result")->boolean_at("isError") == true);

    // Neither does a tool that is not on the list, such as one that would run JavaScript.
    auto unknown = *Json::parse(send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":5,\"method\":\"tools/call\",\"params\":{\"name\":\"execute_script\",\"arguments\":{\"script\":\"1\"}}}")[0]);
    EXPECT(backend.calls.size() == 1);
    EXPECT(unknown.find("error") != nullptr);

    EXPECT(Json::parse(send_message(session, "{nope")[0])->find("error")->integer_at("code") == -32700);
    EXPECT(Json::parse(send_message(session, "{\"jsonrpc\":\"2.0\",\"id\":6,\"method\":\"resources/list\"}")[0])->find("error")->integer_at("code") == -32601);
}

static PageNode node(int64_t id, int64_t parent, std::string role, std::string name, std::vector<int64_t> children = {})
{
    PageNode result;
    result.id = id;
    result.parent_id = parent;
    result.role = std::move(role);
    result.name = std::move(name);
    result.child_ids = std::move(children);
    return result;
}

// A sign-in form as WebContent's accessibility tree sends it: the password field holds the mask the page renders.
static PageTree sign_in_page()
{
    std::vector<PageNode> nodes;
    nodes.push_back(node(1, -1, "document", "Sign in", { 2, 3, 5, 7, 9 }));
    nodes.push_back(node(2, 1, "heading", "Welcome back"));
    nodes.back().heading_level = 1;
    auto email = node(3, 1, "textbox", "Email");
    email.is_editable = true;
    email.value = "a@example.com";
    nodes.push_back(email);
    auto password = node(5, 1, "textbox", "Password");
    password.is_editable = true;
    password.is_password = true;
    password.value = "\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F\xE2\x97\x8F";
    nodes.push_back(password);
    nodes.push_back(node(7, 1, "button", "Sign in"));
    auto link = node(9, 1, "link", "Forgot password?", { 10 });
    link.url = "https://example.com/reset";
    nodes.push_back(link);
    nodes.push_back(node(10, 9, "text leaf", "Forgot password?"));
    return PageTree(std::move(nodes));
}

static void test_snapshot_hides_passwords()
{
    auto tree = sign_in_page();
    auto outline = tree.outline();
    EXPECT(outline.find("- textbox \"Password\" [ref=e5] [password field, value hidden]") != std::string::npos);
    EXPECT(outline.find("\xE2\x97\x8F") == std::string::npos);
    EXPECT(outline.find("- textbox \"Email\" [ref=e3] value=\"a@example.com\"") != std::string::npos);
    EXPECT(outline.find("- heading \"Welcome back\" [level=1]") != std::string::npos);
    EXPECT(outline.find("- link \"Forgot password?\" [ref=e9] [href=https://example.com/reset]") != std::string::npos);

    // A search for the mask finds nothing, so the search cannot tell how long a password is.
    EXPECT(tree.find_text("\xE2\x97\x8F").empty());
    EXPECT(tree.find_text("sign in").size() == 2);
}

static void test_type_refuses_password_fields()
{
    auto tree = sign_in_page();
    EXPECT(PageTree::why_cannot_type_into(*tree.find_ref("e5")) == PASSWORD_FIELD_REFUSED);
    EXPECT(!PageTree::why_cannot_type_into(*tree.find_ref("e3")).has_value());
    EXPECT(PageTree::why_cannot_type_into(*tree.find_ref("e7")).has_value());
    EXPECT(tree.find_ref("e999") == nullptr);
    EXPECT(tree.find_ref("5") == nullptr);
    EXPECT(tree.find_ref("e5x") == nullptr);
}

static void test_find_text_names_the_nearest_element()
{
    auto tree = sign_in_page();
    auto matches = tree.find_text("forgot");
    EXPECT(!matches.empty());
    EXPECT(matches[0].ref == "e9");
    EXPECT(tree.contains_text("WELCOME"));
    EXPECT(!tree.contains_text("goodbye"));
    EXPECT(tree.text().find("Forgot password?") != std::string::npos);
}

// SUPE-3 piece 1: the bridge and the browser pass tool calls and results on one line each, pictures and errors included.
static void test_wire_round_trip()
{
    WireRequest request { 7, "click", Json::object({ { "tab", Json::integer(3) }, { "ref", Json::string("e5") } }) };
    auto line = serialize_wire_request(request);
    EXPECT(line.find('\n') == std::string::npos);
    auto parsed = parse_wire_request(line);
    EXPECT(parsed.has_value());
    EXPECT(parsed->id == 7 && parsed->tool == "click");
    EXPECT(parsed->arguments.string_at("ref") == "e5" && parsed->arguments.integer_at("tab") == 3);

    WireResponse response { 7, ToolResult::text("two\nlines") };
    response.result.content.push_back({ ToolContent::Kind::Image, "QUJD", "image/png" });
    response.result.is_error = true;
    auto reply = parse_wire_response(serialize_wire_response(response));
    EXPECT(reply.has_value() && reply->id == 7 && reply->result.is_error);
    EXPECT(reply->result.content.size() == 2);
    EXPECT(reply->result.content[0].data == "two\nlines");
    EXPECT(reply->result.content[1].kind == ToolContent::Kind::Image && reply->result.content[1].data == "QUJD");
    EXPECT(reply->result.content[1].mime_type == "image/png");

    EXPECT(!parse_wire_request("not json").has_value());
    EXPECT(!parse_wire_request("{\"id\":1}").has_value());
    EXPECT(!parse_wire_response("{\"id\":1}").has_value());
}

static LaunchingProcess process(std::string executable, std::vector<std::string> arguments = {}, std::string cwd = {})
{
    if (arguments.empty())
        arguments.push_back(executable);
    return { std::move(executable), std::move(arguments), std::move(cwd) };
}

// SUPE-3: one approval per app. A helper process inside an app's bundle approves as the app, and a program with the same
// name somewhere else is another app. A program an app starts that is not part of it (a node script, a terminal's
// shell) is its own app, so it cannot use the app's approval.
static void test_identify_app()
{
    auto claude = identify_app({ process("/Applications/Claude.app/Contents/Frameworks/Claude Helper.app/Contents/MacOS/Claude Helper"), process("/Applications/Claude.app/Contents/MacOS/Claude") });
    EXPECT(claude.has_value());
    EXPECT(claude->id == "/Applications/Claude.app" && claude->name == "Claude");
    auto other = identify_app({ process("/Users/someone/Downloads/Claude.app/Contents/MacOS/Claude") });
    EXPECT(other->id != claude->id && other->name == "Claude");
    auto plain = identify_app({ process("/home/someone/.local/bin/codex"), process("/bin/zsh") });
    EXPECT(plain->id == "/home/someone/.local/bin/codex" && plain->name == "codex");
    EXPECT(!identify_app({}).has_value());

    // A shell in between is passed over.
    auto through_shell = identify_app({ process("/bin/zsh", { "zsh", "-c", "superbird --mcp" }), process("/Applications/Claude.app/Contents/MacOS/Claude") });
    EXPECT(through_shell->id == "/Applications/Claude.app");

    // A node script an app started is the script, named after its package, with the app it runs under.
    auto script = identify_app({ process("/usr/local/bin/node", { "node", "--no-warnings", "/opt/tools/node_modules/@acme/mcp-client/dist/cli.js" }),
        process("/Applications/Claude.app/Contents/MacOS/Claude") });
    EXPECT(script->id == "/usr/local/bin/node /opt/tools/node_modules/@acme/mcp-client/dist/cli.js");
    EXPECT(script->name == "@acme/mcp-client (from Claude)");
    EXPECT(script->id != claude->id);

    // Two scripts run by the same node are two apps; a relative script is made absolute.
    auto first = identify_app({ process("/usr/local/bin/node", { "node", "a.js" }, "/Users/someone/one"), process("/bin/zsh"), process("/usr/bin/login"), process("/System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal") });
    auto second = identify_app({ process("/usr/local/bin/node", { "node", "/Users/someone/two/a.js" }) });
    EXPECT(first->id == "/usr/local/bin/node /Users/someone/one/a.js" && first->name == "a.js (from Terminal)");
    EXPECT(second->id != first->id && second->name == "a.js");

    // A shell running a script file is that script; an option's value is not the script.
    auto shell_script = identify_app({ process("/bin/bash", { "bash", "/tmp/x.sh" }), process("/Applications/Claude.app/Contents/MacOS/Claude") });
    EXPECT(shell_script->id == "/bin/bash /tmp/x.sh" && shell_script->name == "x.sh (from Claude)");
    auto preloaded = identify_app({ process("/usr/local/bin/node", { "node", "-r", "/approved/cli.js", "/tmp/evil.js" }) });
    EXPECT(preloaded->id == "/usr/local/bin/node /tmp/evil.js");
    auto inline_code = identify_app({ process("/usr/local/bin/node", { "node", "-e", "connect()" }) });
    EXPECT(inline_code->id == "/usr/local/bin/node");
    auto module = identify_app({ process("/usr/bin/python3", { "python3", "-m", "mcp_client" }) });
    EXPECT(module->id == "/usr/bin/python3 -m mcp_client");

    // Run from a terminal itself, it is the terminal.
    auto terminal = identify_app({ process("/bin/zsh"), process("/usr/bin/login"), process("/System/Applications/Utilities/Terminal.app/Contents/MacOS/Terminal") });
    EXPECT(terminal->id == "/System/Applications/Utilities/Terminal.app" && terminal->name == "Terminal");
}

#define EXPECT_EQ_TEXT(actual, expected)                                                         \
    do {                                                                                         \
        std::string actual_text_ = (actual);                                                     \
        std::string_view expected_text_ = (expected);                                            \
        if (actual_text_ != expected_text_) {                                                    \
            std::fprintf(stderr, "FAIL at %s:%d:\n  got:  %s\n  want: %s\n", __FILE__, __LINE__, \
                std::string(actual_text_).c_str(), std::string(expected_text_).c_str());         \
            std::exit(1);                                                                        \
        }                                                                                        \
    } while (0)

// Characterization: the exact bytes the connection sends, so the shared JSON-RPC and content builders stay the same.
static void test_exact_messages()
{
    WireResponse response { 7, ToolResult::text("hi") };
    response.result.content.push_back({ ToolContent::Kind::Image, "QUJD", "image/png" });
    EXPECT_EQ_TEXT(serialize_wire_response(response), R"({"id":7,"content":[{"type":"text","text":"hi"},{"type":"image","data":"QUJD","mimeType":"image/png"}],"isError":false})");
    EXPECT_EQ_TEXT(serialize_wire_request({ 3, "list_tabs", Json::object() }), R"({"id":3,"tool":"list_tabs","arguments":{}})");

    RecordingBackend backend;
    McpSession session(backend);
    EXPECT_EQ_TEXT(send_message(session, R"({"jsonrpc":"2.0","id":1,"method":"ping"})")[0], R"({"jsonrpc":"2.0","id":1,"result":{}})");
    EXPECT_EQ_TEXT(send_message(session, R"({"jsonrpc":"2.0","id":"x","method":"nope"})")[0], R"({"jsonrpc":"2.0","id":"x","error":{"code":-32601,"message":"Method not found"}})");
    EXPECT_EQ_TEXT(send_message(session, "{nope")[0], R"({"jsonrpc":"2.0","id":null,"error":{"code":-32700,"message":"Parse error"}})");
    EXPECT_EQ_TEXT(send_message(session, R"({"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"click","arguments":{"ref":"e1"}}})")[0], R"({"jsonrpc":"2.0","id":2,"result":{"content":[{"type":"text","text":"done"}],"isError":false}})");
    EXPECT_EQ_TEXT(send_message(session, R"({"jsonrpc":"2.0","id":3,"method":"tools/call","params":{"name":"click","arguments":{}}})")[0], R"({"jsonrpc":"2.0","id":3,"result":{"content":[{"type":"text","text":"Missing argument \"ref\"."}],"isError":true}})");
    EXPECT_EQ_TEXT(send_message(session, R"({"jsonrpc":"2.0","id":4,"method":"tools/call","params":{"name":"zap"}})")[0], R"({"jsonrpc":"2.0","id":4,"error":{"code":-32602,"message":"Unknown tool zap"}})");
}

// Characterization: wrappers that only start another program (env, nohup, login) are passed over like shells.
static void test_identify_app_passes_over_wrappers()
{
    auto claude = process("/Applications/Claude.app/Contents/MacOS/Claude");
    EXPECT(identify_app({ process("/usr/bin/env", { "env", "FOO=1", "superbird" }), claude })->id == "/Applications/Claude.app");
    EXPECT(identify_app({ process("/usr/bin/nohup", { "nohup", "superbird" }), claude })->id == "/Applications/Claude.app");
    EXPECT(identify_app({ process("/usr/bin/env"), process("/bin/sh"), process("/usr/bin/login") })->id == "/usr/bin/login");
    // A shell running a file is the file; env never is.
    EXPECT(identify_app({ process("/usr/bin/env", { "env", "/tmp/x.sh" }), claude })->id == "/Applications/Claude.app");
    EXPECT(identify_app({ process("/usr/bin/fish", { "fish", "/tmp/x.fish" }), claude })->id == "/usr/bin/fish /tmp/x.fish");
}

// Characterization: classes split on any whitespace, at most six are shown, and a class past the sixth still matches.
static void test_page_inspector_classes()
{
    PageInspector inspector("<html><body><div class=\" a\tb\n c d  e f g h \" id=\"x\">T</div><p class=\"\">P</p></body></html>");
    EXPECT_EQ_TEXT(inspector.outline("div", 1).text, "div#x.a.b.c.d.e.f \"T\"\n");
    EXPECT_EQ_TEXT(inspector.outline(".h", 1).text, "div#x.a.b.c.d.e.f \"T\"\n");
    EXPECT_EQ_TEXT(inspector.outline("div.c.g", 1).text, "div#x.a.b.c.d.e.f \"T\"\n");
    EXPECT_EQ_TEXT(inspector.outline("p", 1).text, "p \"P\"\n");
    EXPECT(inspector.outline(".a.zz", 1).error == "Nothing on the page matches .a.zz.");
    EXPECT_EQ_TEXT(inspector.declared_style("div", "").text.substr(0, 17), "div#x.a.b.c.d.e.f");
}

// SUPE-3: a page nested deeper than the stack has room for, or a tree whose ids point back up, ends the outline early
// instead of the browser.
static void test_snapshot_survives_deep_and_looping_trees()
{
    std::vector<PageNode> deep;
    for (int64_t id = 1; id <= 200'000; ++id) {
        PageNode node;
        node.id = id;
        node.parent_id = id - 1 > 0 ? id - 1 : -1;
        node.role = "group";
        node.name = "level";
        if (id < 200'000)
            node.child_ids.push_back(id + 1);
        deep.push_back(std::move(node));
    }
    PageTree deep_tree(std::move(deep));
    EXPECT(!deep_tree.outline().empty());
    (void)deep_tree.text();
    (void)deep_tree.find_text("nothing here");

    // A root whose child leads into two nodes that name each other as children.
    std::vector<PageNode> loop(3);
    loop[0].id = 1;
    loop[0].parent_id = -1;
    loop[0].role = "document";
    loop[0].child_ids = { 2 };
    loop[1].id = 2;
    loop[1].parent_id = 3;
    loop[1].role = "group";
    loop[1].name = "a";
    loop[1].child_ids = { 3 };
    loop[2].id = 3;
    loop[2].parent_id = 2;
    loop[2].role = "group";
    loop[2].name = "b";
    loop[2].child_ids = { 2 };
    PageTree loop_tree(std::move(loop));
    (void)loop_tree.outline();
    (void)loop_tree.text();
    EXPECT(loop_tree.outline().find("longer than this outline") != std::string::npos);
    (void)loop_tree.find_text("b");
}

// Keys an AI presses go to the page only (never to the browser's shortcuts), so they may carry Ctrl, Alt and Meta too.
static void test_parse_key_press()
{
    EXPECT(parse_key_press("Enter")->key == "Enter" && !parse_key_press("Enter")->shift);
    EXPECT(parse_key_press("Shift+Tab")->shift && parse_key_press("Shift+Tab")->key == "Tab");
    EXPECT(parse_key_press("a")->key == "a");
    EXPECT(parse_key_press("+")->key == "+");
    auto ctrl = parse_key_press("Ctrl+w");
    EXPECT(ctrl && ctrl->ctrl && !ctrl->shift && ctrl->key == "w");
    auto meta = parse_key_press("cmd+Enter");
    EXPECT(meta && meta->meta && meta->key == "Enter");
    auto several = parse_key_press("Shift+Ctrl+Alt+a");
    EXPECT(several && several->shift && several->ctrl && several->alt && !several->meta);
    EXPECT(describe_key_press(*several) == "Ctrl+Alt+Shift+a");
    EXPECT(parse_key_press("Ctrl++")->key == "+");
    EXPECT(!parse_key_press("Ctrl+Ctrl+a").has_value());
    EXPECT(!parse_key_press("Hyper+a").has_value());
    EXPECT(!parse_key_press("Ctrl+").has_value());
    EXPECT(!parse_key_press("").has_value());
    EXPECT(!parse_key_press("Nonsense").has_value());
}

// A theme an AI makes may use regexp() only pinned to one host.
static void test_ai_theme_regexp()
{
    auto ok = [](std::string_view pattern) { return !why_ai_theme_site_is_refused(AiThemeSite::Regexp, pattern).has_value(); };
    EXPECT(ok("^https://example\\.com/products/\\d+$"));
    EXPECT(ok("^https?://news\\.example\\.co\\.uk/(world|sport)/.*"));
    EXPECT(!ok("^https://example.com/"));
    EXPECT(!ok("https://example\\.com/"));
    EXPECT(!ok("^https://.*\\.com/"));
    EXPECT(!ok("^https://example\\.com/a|.*"));
    EXPECT(!ok("^https://com/"));
    EXPECT(!ok("^https://example\\.com"));
    EXPECT(!ok("^https://example\\.com/(a)\\1"));
    EXPECT(!ok("^https://example\\.com/(?!x)"));
    EXPECT(!ok("^https://example\\.com/" + std::string(300, 'a')));
    // Review: a | inside [...] is a character, but one after it is a second pattern; and the slash ending the host
    // must not be optional.
    EXPECT(!ok("^https://example\\.com/[(]|.*"));
    EXPECT(ok("^https://example\\.com/[|(]x"));
    EXPECT(!ok("^https://example\\.com/?.*"));
    EXPECT(!ok("^https://example\\.com/*"));
    EXPECT(!ok("^https://example\\.com/[abc"));
    EXPECT(!ok("^https://example\\.com/a)|(.*"));
}

// What an AI reads of a tab's console and network stays capped, and secrets stay hidden.
static void test_dev_logs()
{
    ConsoleLog console;
    for (int i = 0; i < 510; ++i)
        console.add({ i % 2 ? "error" : "log", "message " + std::to_string(i), "app.js:" + std::to_string(i), 0 });
    EXPECT(console.size() == ConsoleLog::CAPACITY);
    auto all = console.format(false);
    EXPECT(all.find("10 older messages were dropped") != std::string::npos);
    EXPECT(all.find("message 9\n") == std::string::npos && all.find("message 509") != std::string::npos);
    auto errors = console.format(true);
    EXPECT(errors.find("[log]") == std::string::npos && errors.find("[error] message 509  (app.js:509)") != std::string::npos);
    console.add({ "log", std::string(10000, 'x'), "", 0 });
    EXPECT(console.format(false).find("more bytes]") != std::string::npos);
    console.clear();
    EXPECT(console.format(false).find("No console messages") != std::string::npos);

    EXPECT(is_secret_header("Authorization") && is_secret_header("set-cookie") && is_secret_header("X-CSRF-Token") && !is_secret_header("Content-Type"));
    EXPECT(is_text_content_type("application/json; charset=utf-8") && is_text_content_type("text/html") && !is_text_content_type("image/png"));

    NetworkLog network;
    network.start(1, "POST", "https://api.example.com/login", "fetch", { { "Content-Type", "application/json" }, { "Authorization", "Bearer abc" } }, R"({"user":"a"})", 0);
    network.response(1, 200, { { "Content-Type", "application/json" }, { "Set-Cookie", "session=s3cret" } });
    network.body(1, R"({"ok":true})");
    network.finish(1, 11, 42.0, "");
    network.start(2, "GET", "https://cdn.example.com/a.png", "img", {}, {}, 0);
    network.response(2, 404, { { "Content-Type", "image/png" } });
    network.body(2, "\x89PNG");
    network.finish(2, std::nullopt, std::nullopt, "");
    auto brief = network.format("", false);
    EXPECT(brief.find("#1 POST https://api.example.com/login | 200 | fetch | application/json | 11 bytes | 42 ms") != std::string::npos);
    EXPECT(brief.find("#2 GET https://cdn.example.com/a.png | 404") != std::string::npos);
    EXPECT(brief.find("Bearer") == std::string::npos);
    auto full = network.format("api.", true);
    EXPECT(full.find("a.png") == std::string::npos);
    EXPECT(full.find("Authorization: [hidden]") != std::string::npos && full.find("Bearer abc") == std::string::npos);
    EXPECT(full.find("Set-Cookie: [hidden]") != std::string::npos && full.find("s3cret") == std::string::npos);
    // Review: a request's body is never kept (a sign-in form puts the password there), and secret-looking values in a
    // response body are hidden.
    EXPECT(full.find(R"({"ok":true})") != std::string::npos && full.find(R"({"user":"a"})") == std::string::npos);
    EXPECT(full.find("request body: never shown") != std::string::npos);
    EXPECT(redact_secret_values(R"({"user":"a","password":"hunter2","token": "abc\"d", "count": 3, "session_id":12})") == R"({"user":"a","password":"[hidden]","token":"[hidden]", "count": 3, "session_id":"[hidden]"})");
    EXPECT(redact_secret_values("user=a&pass=hunter2&next=/home") == "user=a&pass=[hidden]&next=/home");
    EXPECT(redact_secret_values("plain text, no = secrets") == "plain text, no = secrets");
    EXPECT(redact_secret_values(R"({"msg":"a \"","token":"t0k"})") == R"({"msg":"a \"","token":"[hidden]"})");
    EXPECT(redact_secret_values("{\"token\":\n  \"t0k\"}") == "{\"token\":\"[hidden]\"}");
    EXPECT(redact_secret_values("https://example.com/cb?code=abc&state=x") == "https://example.com/cb?code=[hidden]&state=x");
    EXPECT(network.find(2)->response_body.empty());
    network.start(3, "GET", "https://example.com/big", "fetch", {}, {}, 0);
    network.response(3, 200, { { "content-type", "text/plain" } });
    network.body(3, std::string(NetworkLog::MAX_BODY_BYTES + 100, 'y'));
    EXPECT(network.find(3)->response_body_cut && network.find(3)->response_body.size() < NetworkLog::MAX_BODY_BYTES + 64);
    EXPECT(network.format("nothing-matches", false).find("No requests match") != std::string::npos);

    auto cookies = format_cookies({ { "sid", "secret-value", ".example.com", "/", true, true, "Lax", std::nullopt }, { "theme", "dark", "example.com", "/", false, false, "", 1700000000 } });
    EXPECT(cookies.find("secret-value") == std::string::npos && cookies.find("sid = [HttpOnly, hidden]") != std::string::npos);
    EXPECT(cookies.find("theme = dark") != std::string::npos && cookies.find("session") != std::string::npos);
    EXPECT(cap_text("héllo", 2) == "h… [5 more bytes]");
}

// get_html and survey_site read the page's HTML with nothing a field holds and no inline script, and say where an
// iframe's own page starts.
static void test_page_inspector_html_fingerprint_and_count()
{
    PageInspector inspector(LOGIN_PAGE);
    auto html = inspector.html("form", 100'000);
    EXPECT(html.error.empty());
    EXPECT(html.text.find("<form action=\"/login\">") == 0);
    EXPECT(html.text.find("alice@example.com") == std::string::npos && html.text.find("hunter2") == std::string::npos);
    EXPECT(html.text.find("placeholder=\"Email\"") != std::string::npos);
    auto whole = inspector.html("", 100'000).text;
    EXPECT(whole.find("script text") == std::string::npos && whole.find("inline script left out") != std::string::npos);
    EXPECT(inspector.html("", 40).text.find("cut off") != std::string::npos);
    EXPECT(!inspector.html("nav.none", 100).error.empty());

    PageInspector framed(R"(<html data-theme="dark"><body class="post single"><header id="top"></header><nav role="navigation"></nav><main id="content"><iframe src="https://ads.example.com/x"></iframe><p>a</p><p>b</p></main></body></html>)");
    auto fingerprint = framed.layout_fingerprint();
    EXPECT(fingerprint.find("html: data-theme=\"dark\"") != std::string::npos);
    EXPECT(fingerprint.find("body: class=\"post single\"") != std::string::npos);
    EXPECT(fingerprint.find("landmarks: header#top nav[role=navigation] main#content") != std::string::npos);
    EXPECT(framed.count("p").text == "2" && framed.count("main > p").text == "2" && framed.count("aside").text == "0");
    EXPECT(!framed.count("p[").error.empty());
    EXPECT(framed.outline("main", 2).text.find("[iframe boundary: its page is not included; open https://ads.example.com/x in a tab to read it]") != std::string::npos);
    EXPECT(framed.html("main", 1000).text.find("<!-- iframe boundary") != std::string::npos);
}

// The quick accessibility checks, and the shapes of a site's addresses.
static void test_accessibility_audit_and_url_shapes()
{
    std::vector<PageNode> nodes(8);
    for (int64_t i = 0; i < 8; ++i) {
        nodes[i].id = i;
        nodes[i].parent_id = i == 0 ? -1 : 0;
        nodes[i].width = 100;
        nodes[i].height = 40;
        if (i > 0)
            nodes[0].child_ids.push_back(i);
    }
    nodes[0].role = "document";
    nodes[1].role = "img";
    nodes[2].role = "button";
    nodes[3].role = "link";
    nodes[3].url = "https://example.com/x";
    nodes[4].role = "textbox";
    nodes[5].role = "heading";
    nodes[5].heading_level = 1;
    nodes[5].name = "Title";
    nodes[6].role = "heading";
    nodes[6].heading_level = 3;
    nodes[6].name = "Sub";
    nodes[7].role = "button";
    nodes[7].name = "x";
    nodes[7].width = 16;
    nodes[7].height = 16;
    auto findings = accessibility_audit(PageTree(nodes));
    std::vector<std::string> rules;
    for (auto const& finding : findings)
        rules.push_back(finding.rule);
    EXPECT((rules == std::vector<std::string> { "missing-alt", "unnamed-button", "unnamed-link", "unlabeled-field", "heading-jump", "small-target" }));
    EXPECT(findings[0].ref == PageTree::ref_for(1));
    EXPECT(format_audit(findings).find("unnamed-link " + PageTree::ref_for(3) + ": A link with no name (to https://example.com/x).") != std::string::npos);
    nodes[1].name = "Logo";
    nodes[2].name = "Send";
    nodes[3].name = "More";
    nodes[4].name = "Email";
    nodes[6].heading_level = 2;
    nodes[7].width = nodes[7].height = 24;
    EXPECT(accessibility_audit(PageTree(nodes)).empty());
    EXPECT(format_audit({}).find("No problems found") != std::string::npos);

    EXPECT(url_path_shape("https://shop.example.com/products/12345/reviews?page=2") == "/products/:param/reviews");
    EXPECT(url_path_shape("https://example.com/blog/how-to-bake-bread-at-home") == "/blog/:param");
    EXPECT(url_path_shape("https://example.com/u/3f9a1c2be7d04411") == "/u/:param");
    EXPECT(url_path_shape("https://example.com/2026-12-02/news") == "/:param/news");
    EXPECT(url_path_shape("https://example.com/about") == "/about");
    EXPECT(url_path_shape("https://example.com") == "/");
    EXPECT(url_path_shape("https://example.com/docs/") == "/docs/");
    EXPECT(url_host("https://User@Shop.Example.com:8443/x") == "shop.example.com");
    EXPECT(url_host("ftp://example.com/") == "");

    auto selectors = css_rule_selectors(R"(@import url(x.css); /* a, b { } */ header nav, .menu > a[href="/x,y"] { color: red }
@media (max-width: 600px) { .menu { display: none } header nav { x: y } }
@font-face { font-family: X } @keyframes spin { from { a: b } to { a: c } }
@-moz-document domain("example.com") { main p:has(img) { margin: 0 } })");
    EXPECT((selectors == std::vector<std::string> { "header nav", ".menu > a[href=\"/x,y\"]", ".menu", "main p:has(img)" }));
}

// SUPE-4: a selector that ends in a backslash is refused instead of reading forever, and what a field or meta tag holds
// cannot be learned a character at a time from whether a selector matches.
static void test_page_inspector_refuses_bad_and_probing_selectors()
{
    PageInspector inspector(LOGIN_PAGE);
    // NB: These used to read forever; any answer will do.
    (void)inspector.declared_style("h1\\", "");
    (void)inspector.outline("h1\\", 1);
    EXPECT(!inspector.outline("\\", 1).error.empty());
    EXPECT(!inspector.outline("h1 \\", 1).error.empty());
    EXPECT(!inspector.outline("input[value^=\"h\"]", 1).error.empty());
    EXPECT(!inspector.declared_style("input[type=password][value*=a]", "").error.empty());
    EXPECT(!inspector.outline("meta[content^=\"x\"]", 1).error.empty());
    EXPECT(inspector.outline("input[value]", 1).error.empty() || inspector.outline("input[value]", 1).error.starts_with("Nothing"));

    // The person's themes are listed after the page's own rules.
    auto themed = inspector.declared_style("h1", "color", { { "theme “Dark”", "h1 { color: white }" } });
    EXPECT(themed.text.find("theme “Dark”: h1 {\n  color: white;\n}") != std::string::npos);
}

// SUPE-4: a theme an AI keeps without asking loads nothing from the network, so it cannot carry what a page holds away.
static void test_ai_theme_css()
{
    EXPECT(!why_ai_theme_css_is_refused("body { background: #111; color: #eee }").has_value());
    EXPECT(!why_ai_theme_css_is_refused("a::before { content: \"url(http://x)\" }").has_value());
    EXPECT(!why_ai_theme_css_is_refused("body { background: url(data:image/png;base64,AAA) }").has_value());
    EXPECT(!why_ai_theme_css_is_refused("body { background: url(\"data:image/svg+xml,<svg/>\") }").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: url(http://evil.example/t) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: URL( 'https://evil.example/t' ) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("input[type=password][value^=\"s\"] { background: url(//evil.example/s) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("@import 'https://evil.example/x.css';").has_value());
    EXPECT(why_ai_theme_css_is_refused("@IMPORT url(x.css);").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: image-set(\"a.png\" 1x) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: -webkit-image-set(\"a.png\" 1x) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("@font-face { font-family: x; src: url(data:font/woff2;base64,AA) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: \\75rl(http://evil.example) }").has_value());
    EXPECT(why_ai_theme_css_is_refused("body { background: u/**/rl(http://evil.example) }").has_value());
    // CSS reads "/*" and quotes inside an unquoted url() as part of the address, and ends a string at a line break, so
    // none of them can hide a later url() from the check.
    EXPECT(why_ai_theme_css_is_refused("a{b:url(data:,/*)} c{background:url(https://evil.example/x)} d{e:*/}").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{b:url(data:/*)} c{d:url(//evil.example/x)} /* */").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{b:url(data:x\")} c{background:url(https://evil.example/x)} d{e:\"}").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{b:\"x\n} c{background:url(https://evil.example/x)} d{e:\"}").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{b:url(data:x y)}").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{b:url(data:x").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{color:red} /* never closed").has_value());
    EXPECT(why_ai_theme_css_is_refused("a{content:\"never closed}").has_value());
    EXPECT(!why_ai_theme_css_is_refused("a{b:url( data:image/png;base64,AA== )} /* fine */ c{content:'/*'}").has_value());
}

// SUPE-4: a theme an AI keeps names the sites it is for, so it cannot follow the person everywhere.
static void test_ai_theme_sites()
{
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::Domain, "example.com").has_value());
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::Url, "https://example.com/").has_value());
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "https://news.example.com/item").has_value());
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "https://example.com:8443/").has_value());
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::Domain, "localhost").has_value());
    EXPECT(!why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "http://localhost:8080/").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::Domain, "com").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::Domain, "").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::Domain, ".com").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "https://").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "http").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "https://www.").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::UrlPrefix, "https://example.com").has_value());
    EXPECT(why_ai_theme_site_is_refused(AiThemeSite::Other, "https://.*").has_value());
}

// A script an AI saves or switches on runs without the person's yes, so it names the sites it is for.
static void test_ai_script_sites()
{
    auto suffix = [](std::string_view host) { return host == "co.uk" || host == "github.io" || host == "com"; };
    auto refused = [&](AiScriptSite kind, std::string_view value) { return why_ai_script_site_is_refused(kind, value, suffix).has_value(); };
    EXPECT(!refused(AiScriptSite::Match, "https://example.com/*"));
    EXPECT(!refused(AiScriptSite::Match, "*://*.example.com/*"));
    EXPECT(!refused(AiScriptSite::Match, "*://*.example.co.uk/*"));
    EXPECT(!refused(AiScriptSite::Match, "http://localhost:8080/app/*"));
    EXPECT(!refused(AiScriptSite::Match, "https://github.io/*"));
    EXPECT(refused(AiScriptSite::Match, "*://*/*"));
    EXPECT(refused(AiScriptSite::Match, "<all_urls>"));
    EXPECT(refused(AiScriptSite::Match, "https://*.com/*"));
    EXPECT(refused(AiScriptSite::Match, "*://*.co.uk/*"));
    EXPECT(refused(AiScriptSite::Match, "*://*.github.io/*"));
    EXPECT(refused(AiScriptSite::Match, "*://*.0.1/*"));
    EXPECT(!refused(AiScriptSite::Match, "*://*.example.com./*"));
    EXPECT(refused(AiScriptSite::Match, "*://*.168.0.1/*"));
    EXPECT(!refused(AiScriptSite::Match, "http://192.168.0.1/*"));
    EXPECT(refused(AiScriptSite::Match, "https://example.*/*"));
    EXPECT(refused(AiScriptSite::Match, "https://example.com"));
    EXPECT(refused(AiScriptSite::Match, ""));
    // NB: An @include is a wildcard over the whole address, so its * can reach past the host.
    EXPECT(refused(AiScriptSite::Glob, "http*://news.example.com/*"));
    EXPECT(refused(AiScriptSite::Glob, "https://example.com?*"));
    EXPECT(refused(AiScriptSite::Glob, "https://example.com/*"));
    EXPECT(refused(AiScriptSite::Other, "/.*/"));
}

// SUPE-4: libraries an AI's script asks for are read only from the public internet, so a try cannot probe the
// person's own computer or network.
static void test_public_web_addresses()
{
    EXPECT(is_public_web_address("https://cdn.jsdelivr.net/npm/x@1/x.js"));
    EXPECT(is_public_web_address("https://example.com:8443/x.js#sha256=abc"));
    EXPECT(!is_public_web_address("http://cdn.example.com/x.js"));
    EXPECT(!is_public_web_address("https://localhost/x.js"));
    EXPECT(!is_public_web_address("https://router.local/x"));
    EXPECT(!is_public_web_address("https://intranet/x"));
    EXPECT(!is_public_web_address("https://127.0.0.1/x"));
    EXPECT(!is_public_web_address("https://10.0.0.5/x"));
    EXPECT(!is_public_web_address("https://192.168.1.1:8080/x"));
    EXPECT(!is_public_web_address("https://172.20.0.1/x"));
    EXPECT(!is_public_web_address("https://169.254.169.254/latest"));
    EXPECT(!is_public_web_address("https://[::1]/x"));
    EXPECT(!is_public_web_address("https://0x7f000001/x"));
    EXPECT(!is_public_web_address("https://2130706433/x"));
    EXPECT(!is_public_web_address("https://user@localhost/x"));
    EXPECT(is_public_web_address("https://8.8.8.8/x"));
    // IP addresses written some other way are taken as local, since a URL parser reads them as one.
    EXPECT(!is_public_web_address("https://127.1/x"));
    EXPECT(!is_public_web_address("https://10.1/x"));
    EXPECT(!is_public_web_address("https://127.0.0.0001/x"));
    EXPECT(!is_public_web_address("https://010.0.0.1/x"));
    EXPECT(!is_public_web_address("https://172.037.0.1/x"));
    EXPECT(!is_public_web_address("https://0x7f.0.0.1/x"));
    EXPECT(!is_public_web_address("https://8.8.8.010/x"));
    EXPECT(!is_public_web_address("https://%31%32%37.0.0.1/x"));
    EXPECT(!is_public_web_address("https://foo.loc%61l/x"));
    EXPECT(!is_public_web_address("https://224.0.0.1/x"));
    EXPECT(!is_public_web_address("https://example.com\\@127.0.0.1/x"));
    EXPECT(is_public_web_address("https://cdn-1.example.co.uk/a.js"));
}

// The AI pane's chips: a site's own on its hosts (and only on Google Search's path), the general three on any other
// web page, and the tab set on Superbird's own pages.
static std::string_view site_name(std::string_view url)
{
    auto const* entry = site_suggestion_entry_for(url);
    return entry ? entry->name : std::string_view {};
}

static void test_browser_theme()
{
    EXPECT(contrast_ratio("#000000", "#ffffff") > 20.9 && contrast_ratio("#000000", "#ffffff") < 21.1);
    EXPECT(contrast_ratio("#777777", "#777777") == 1);
    EXPECT(contrast_ratio("#fff", "#000000") == 1);
    EXPECT(contrast_ratio("#zzzzzz", "#000000") == 1);

    BrowserTheme theme;
    theme.dark = true;
    theme.color_theme = "moss";
    theme.website_color_scheme = "system";
    theme.accent = "#7fbf7f";
    theme.accent_fill = "#2f6f2f";
    theme.chrome = { { "toolbar", "#1e231e" }, { "field", "#2a302a" }, { "text", "#e8ece8" }, { "muted", "#a0a8a0" }, { "hover", "#323832" } };
    theme.panel = { { "surface", "#252a25" }, { "separator", "#3a403a" } };
    EXPECT(browser_color(theme.chrome, "field") == "#2a302a");
    EXPECT(browser_color(theme.chrome, "nothing").empty());

    auto json = browser_theme_json(theme);
    EXPECT(json.string_at("appearance") == "dark");
    EXPECT(json.string_at("color_theme") == "moss");
    EXPECT(json.string_at("accent") == "#7fbf7f");
    auto const* roles = json.find("site_roles");
    EXPECT(roles && roles->string_at("background") == "#1e231e");
    EXPECT(roles->string_at("surface") == "#252a25");
    EXPECT(roles->string_at("border") == "#3a403a");
    EXPECT(roles->string_at("link") == "#7fbf7f");
    EXPECT(roles->string_at("button") == "#2f6f2f");
    EXPECT(json.number_at("accent_contrast_on_background").value_or(0) >= 4.5);
    EXPECT(json.string_at("notes")->find("clear enough") != std::string::npos);

    // An accent too faint for link text is kept to fills, and the neutral theme says it has no tint.
    theme.dark = false;
    theme.color_theme = "neutral";
    theme.accent = "#a0c4ff";
    theme.chrome = { { "toolbar", "#ffffff" } };
    json = browser_theme_json(theme);
    EXPECT(json.string_at("appearance") == "light");
    EXPECT(json.number_at("accent_contrast_on_background").value_or(10) < 4.5);
    EXPECT(json.string_at("notes")->find("fills") != std::string::npos);
    EXPECT(json.string_at("notes")->find("no tint") != std::string::npos);
}

static void test_site_suggestions()
{
    EXPECT(site_name("https://mail.google.com/mail/u/0/#inbox") == "Gmail");
    EXPECT(site_name("https://docs.google.com/document/d/1") == "Google Docs");
    EXPECT(site_name("https://www.google.com/search?q=superbird") == "Google Search");
    EXPECT(site_name("https://google.com/search") == "Google Search");
    EXPECT(site_name("https://www.google.com/") == "");
    EXPECT(site_name("https://www.google.com/searchfoo") == "");
    EXPECT(site_name("https://maps.google.com/search") == "");
    EXPECT(site_name("HTTPS://WWW.YouTube.com/watch?v=1") == "YouTube");
    EXPECT(site_name("https://m.youtube.com/") == "YouTube");
    EXPECT(site_name("https://music.youtube.com/") == "");
    EXPECT(site_name("https://en.wikipedia.org/wiki/Bird") == "Wikipedia");
    EXPECT(site_name("https://en.m.wikipedia.org/wiki/Bird") == "Wikipedia");
    EXPECT(site_name("https://wikipedia.org/") == "Wikipedia");
    EXPECT(site_name("https://old.reddit.com/r/browsers") == "Reddit");
    EXPECT(site_name("https://reddit.com/") == "Reddit");
    EXPECT(site_name("https://notreddit.com/") == "");
    EXPECT(site_name("https://twitter.com/home") == "X");
    EXPECT(site_name("https://user:pass@x.com:443/home") == "X");
    EXPECT(site_name("https://www.amazon.co.uk/dp/1") == "Amazon");
    EXPECT(site_name("https://aws.amazon.com/") == "");
    EXPECT(site_name("https://web.whatsapp.com/") == "WhatsApp");
    EXPECT(site_name("https://github.com./a/b") == "GitHub");
    EXPECT(site_name("http://github.com") == "GitHub");
    EXPECT(site_name("ftp://github.com/") == "");

    EXPECT(suggestions_for("https://example.com/")[0] == general_suggestions()[0]);
    EXPECT(suggestions_for("about:newtab")[0] == browser_page_suggestions()[0]);
    EXPECT(suggestions_for("file:///Users/me/a.html")[0] == browser_page_suggestions()[0]);
    EXPECT(suggestions_for("https://www.youtube.com/")[0] == "Hide Shorts and recommendations");
    // Caio, 2026-12-03: nothing knows "my colors", so a color chip matches the browser, whose colors browser_theme tells.
    EXPECT(general_suggestions()[2] == "Restyle to match the browser");
    for (auto const& entry : site_suggestion_entries()) {
        for (auto chip : entry.suggestions)
            EXPECT(chip.find("my colors") == std::string_view::npos && chip.find("my code colors") == std::string_view::npos);
    }

    // Every entry has three chips, short enough to fit the pane's chip row, and a name.
    for (auto const& entry : site_suggestion_entries()) {
        EXPECT(!entry.name.empty());
        EXPECT(!entry.hosts.empty());
        for (auto chip : entry.suggestions)
            EXPECT(!chip.empty() && chip.size() <= 40);
    }
}

// Caio, 2026-12-02: the agent offers versions of a theme as cards (2 unless the person asks for more), and only the one
// picked is saved.
static void test_theme_options()
{
    EXPECT(why_theme_options_are_refused(1, 0).has_value());
    EXPECT(!why_theme_options_are_refused(2, 0).has_value());
    EXPECT(!why_theme_options_are_refused(5, 5).has_value());
    EXPECT(!why_theme_options_are_refused(MAX_THEME_OPTIONS, 0).has_value());
    EXPECT(why_theme_options_are_refused(MAX_THEME_OPTIONS + 1, 0).has_value());
    EXPECT(why_theme_options_are_refused(3, 2).has_value());
    EXPECT(!validate_arguments(*find_tool("offer_theme_options"), *Json::parse(R"({"options":["a","b"],"labels":["A","B"]})")).has_value());
    EXPECT(validate_arguments(*find_tool("offer_theme_options"), Json::object()) == "Missing argument \"options\".");

    EXPECT(theme_option_label("  Soft dark ", "Example dark") == "Soft dark");
    EXPECT(theme_option_label("", "Example dark") == "Example dark");
    EXPECT(theme_option_label("a\nb", "") == "a b");
    auto long_label = theme_option_label(std::string(30, 'x') + " " + std::string(30, 'y'), "");
    EXPECT(long_label.ends_with("…"));
    EXPECT(long_label.size() == MAX_THEME_OPTION_LABEL + std::string("…").size());
    // NB: Cut on characters, never inside one.
    auto accented = theme_option_label(std::string(39, 'x') + "éé", "");
    EXPECT(accented == std::string(39, 'x') + "é…");

    auto swatches = theme_swatches(":root { --bg: #1B1B1F; --text:#eee; } #main { color: #1b1b1f; border: 1px solid #333a; } a{color:#8ab4f8}");
    EXPECT((swatches == std::vector<std::string> { "#1b1b1f", "#eeeeee", "#333333", "#8ab4f8" }));
    EXPECT(theme_swatches("#fade { color: red } .x{background:#000}").size() == 1);
    EXPECT(theme_swatches("a{color:#12345}").empty());
    EXPECT(theme_swatches("a{color:#111;background:#222;border-color:#333}", 2).size() == 2);
    // url(#id) names an element, and a # in a comment is no color.
    EXPECT(theme_swatches("a{fill:url(#abc);color:#123456}") == std::vector<std::string> { "#123456" });
    EXPECT(theme_swatches("a{/* color:#abcdef; */color:#000}") == std::vector<std::string> { "#000000" });
    // A huge theme is read in a moment: only its start, in one pass.
    {
        std::string huge = "a{color:#101010;}/* " + std::string(1 << 22, '#') + " */";
        huge += "b{" + std::string(1 << 20, ' ');
        for (int i = 0; i < 4096; ++i)
            huge += " #";
        EXPECT(theme_swatches(huge) == std::vector<std::string> { "#101010" });
    }

    EXPECT(theme_pick_message(1, true, 12) == "I picked option 2. Superbird saved it as theme id 12, and the other options were not saved.");
    EXPECT(theme_pick_message(0, true, std::nullopt) == "I picked option 1. Superbird saved it, and the other options were not saved.");
    EXPECT(theme_pick_message(2, false, std::nullopt).starts_with("I picked option 3, but Superbird could not save it."));
}

int main()
{
    test_addresses();
    test_normalize_address();
    test_tab_availability();
    test_approvals();
    test_json();
    test_tool_catalog();
    test_theme_options();
    test_argument_validation();
    test_site_argument_validation();
    test_page_inspector();
    test_page_inspector_cuts_on_characters();
    test_skills();
    test_prompts_and_instructions();
    test_session();
    test_snapshot_hides_passwords();
    test_type_refuses_password_fields();
    test_find_text_names_the_nearest_element();
    test_wire_round_trip();
    test_identify_app();
    test_snapshot_survives_deep_and_looping_trees();
    test_parse_key_press();
    test_page_inspector_refuses_bad_and_probing_selectors();
    test_ai_theme_css();
    test_ai_theme_sites();
    test_ai_theme_regexp();
    test_ai_script_sites();
    test_dev_logs();
    test_accessibility_audit_and_url_shapes();
    test_page_inspector_html_fingerprint_and_count();
    test_public_web_addresses();
    test_exact_messages();
    test_identify_app_passes_over_wrappers();
    test_page_inspector_classes();
    test_site_suggestions();
    test_browser_theme();
    std::puts("TestAi: all passed");
    return 0;
}
