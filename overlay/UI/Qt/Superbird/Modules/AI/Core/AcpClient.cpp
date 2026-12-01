/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>

namespace Superbird::Ai {

static constexpr int64_t ACP_PROTOCOL_VERSION = 1;
// The code agents answer a new session with when they need the person to sign in first.
static constexpr int64_t AUTH_REQUIRED = -32000;
static constexpr int64_t METHOD_NOT_FOUND = -32601;
static constexpr size_t MAX_DETAIL = 600;

std::vector<AcpAgent> const& acp_agents()
{
    static std::vector<AcpAgent> const agents {
        { "claude-code", "Claude Code", "@agentclientprotocol/claude-agent-acp@0.113.0" },
        { "codex", "Codex", "@agentclientprotocol/codex-acp@2.12.1" },
    };
    return agents;
}

AcpAgent const* find_acp_agent(std::string_view id)
{
    for (auto const& agent : acp_agents()) {
        if (agent.id == id)
            return &agent;
    }
    return nullptr;
}

std::vector<std::string> acp_launch_arguments(AcpAgent const& agent)
{
    return { "npx", "--yes", std::string(agent.package) };
}

std::optional<std::string> AgentFolders::folder_for(std::string_view agent_id) const
{
    auto it = m_folders.find(std::string(agent_id));
    if (it == m_folders.end() || it->second.empty())
        return std::nullopt;
    return it->second;
}

void AgentFolders::set_folder(std::string agent_id, std::string folder)
{
    m_folders[std::move(agent_id)] = std::move(folder);
}

std::string AgentFolders::to_json() const
{
    auto folders = Json::object();
    for (auto const& [id, folder] : m_folders)
        folders.set(id, Json::string(folder));
    auto root = Json::object();
    root.set("folders", std::move(folders));
    return root.serialize();
}

AgentFolders AgentFolders::from_json(std::string_view text)
{
    AgentFolders result;
    auto root = Json::parse(text);
    if (!root || !root->is_object())
        return result;
    auto const* folders = root->find("folders");
    if (!folders || !folders->is_object())
        return result;
    for (auto const& [id, value] : folders->members()) {
        if (value.is_string() && !value.as_string().empty() && find_acp_agent(id))
            result.m_folders[id] = value.as_string();
    }
    return result;
}

AcpClient::AcpClient(AcpEvents& events, std::function<void(std::string)> send_line)
    : m_events(events)
    , m_send(std::move(send_line))
{
}

void AcpClient::set_state(State state)
{
    if (m_state == state)
        return;
    m_state = state;
    m_events.on_state_changed();
}

void AcpClient::fail(std::string why)
{
    set_state(State::Failed);
    m_events.on_problem(why);
}

void AcpClient::send(Json const& message)
{
    m_send(message.serialize());
}

int64_t AcpClient::request(std::string method, Json params, Pending kind)
{
    auto id = m_next_id++;
    m_pending[id] = kind;
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("id", Json::integer(id));
    message.set("method", Json::string(std::move(method)));
    message.set("params", std::move(params));
    send(message);
    return id;
}

void AcpClient::notify(std::string method, Json params)
{
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("method", Json::string(std::move(method)));
    message.set("params", std::move(params));
    send(message);
}

void AcpClient::respond(Json const& id, Json result)
{
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("id", id);
    message.set("result", std::move(result));
    send(message);
}

void AcpClient::respond_error(Json const& id, int64_t code, std::string text)
{
    auto error = Json::object();
    error.set("code", Json::integer(code));
    error.set("message", Json::string(std::move(text)));
    auto message = Json::object();
    message.set("jsonrpc", Json::string("2.0"));
    message.set("id", id);
    message.set("error", std::move(error));
    send(message);
}

void AcpClient::start(std::string folder, Json mcp_servers)
{
    if (m_state != State::NotStarted && m_state != State::Failed)
        return;
    m_folder = std::move(folder);
    m_mcp_servers = std::move(mcp_servers);
    m_pending.clear();
    set_state(State::Starting);

    // NB: No file or terminal abilities are offered. The agent reads and writes files and runs commands itself in the
    //     folder the person chose, and asks first; the browser reaches it only through the MCP server.
    auto files = Json::object();
    files.set("readTextFile", Json::boolean(false));
    files.set("writeTextFile", Json::boolean(false));
    auto capabilities = Json::object();
    capabilities.set("fs", std::move(files));
    capabilities.set("terminal", Json::boolean(false));
    auto info = Json::object();
    info.set("name", Json::string("superbird"));
    info.set("title", Json::string("Superbird"));
    auto params = Json::object();
    params.set("protocolVersion", Json::integer(ACP_PROTOCOL_VERSION));
    params.set("clientCapabilities", std::move(capabilities));
    params.set("clientInfo", std::move(info));
    request("initialize", std::move(params), Pending::Initialize);
}

void AcpClient::create_session()
{
    auto params = Json::object();
    params.set("cwd", Json::string(m_folder));
    params.set("mcpServers", m_mcp_servers);
    request("session/new", std::move(params), Pending::NewSession);
}

void AcpClient::sign_in(std::string method_id)
{
    if (m_state != State::NeedsSignIn)
        return;
    set_state(State::Starting);
    auto params = Json::object();
    params.set("methodId", Json::string(std::move(method_id)));
    request("authenticate", std::move(params), Pending::SignIn);
}

void AcpClient::send_prompt(std::string text)
{
    if (m_state != State::Ready || text.empty())
        return;
    auto block = Json::object();
    block.set("type", Json::string("text"));
    block.set("text", Json::string(std::move(text)));
    auto params = Json::object();
    params.set("sessionId", Json::string(m_session_id));
    params.set("prompt", Json::array({ std::move(block) }));
    set_state(State::Working);
    request("session/prompt", std::move(params), Pending::Prompt);
}

void AcpClient::stop()
{
    if (m_state != State::Working)
        return;
    if (m_permission) {
        auto outcome = Json::object();
        outcome.set("outcome", Json::string("cancelled"));
        auto result = Json::object();
        result.set("outcome", std::move(outcome));
        respond(m_permission->id, std::move(result));
        m_permission.reset();
        m_events.on_permission_withdrawn();
    }
    auto params = Json::object();
    params.set("sessionId", Json::string(m_session_id));
    notify("session/cancel", std::move(params));
}

void AcpClient::answer_permission(std::string const& option_id)
{
    if (!m_permission)
        return;
    bool offered = false;
    for (auto const& option : m_permission->options)
        offered = offered || option.id == option_id;
    if (!offered)
        return;
    auto outcome = Json::object();
    // NB: The Deny that Superbird adds for an agent that offers none has no option of the agent's; it is a cancellation.
    outcome.set("outcome", Json::string(option_id.empty() ? "cancelled" : "selected"));
    if (!option_id.empty())
        outcome.set("optionId", Json::string(option_id));
    auto result = Json::object();
    result.set("outcome", std::move(outcome));
    respond(m_permission->id, std::move(result));
    m_permission.reset();
}

void AcpClient::process_ended(std::string const& why)
{
    if (m_state == State::NotStarted)
        return;
    if (m_permission) {
        m_permission.reset();
        m_events.on_permission_withdrawn();
    }
    m_pending.clear();
    fail(why);
}

void AcpClient::receive_line(std::string_view line)
{
    auto message = Json::parse(line);
    // NB: A shell that prints a greeting before the adapter starts must not stop the conversation.
    if (!message || !message->is_object())
        return;
    auto const* method = message->find("method");
    auto const* id = message->find("id");
    if (method && method->is_string()) {
        if (id) {
            handle_agent_request(*message);
        } else if (method->as_string() == "session/update") {
            if (auto const* params = message->find("params"))
                handle_update(*params);
        }
        return;
    }
    if (!id || !id->is_integer())
        return;
    auto it = m_pending.find(id->as_integer());
    if (it == m_pending.end())
        return;
    auto kind = it->second;
    m_pending.erase(it);
    handle_response(kind, *message);
}

static std::string error_text(Json const& message)
{
    if (auto const* error = message.find("error")) {
        auto text = error->string_at("message").value_or("The agent reported an error.");
        if (auto const* data = error->find("data"); data && data->is_string() && !data->as_string().empty())
            text += ": " + data->as_string();
        return text;
    }
    return "The agent reported an error.";
}

void AcpClient::handle_response(Pending kind, Json const& message)
{
    auto const* error = message.find("error");
    auto const* result = message.find("result");

    switch (kind) {
    case Pending::Initialize: {
        if (error || !result) {
            fail(error_text(message));
            return;
        }
        m_auth_methods.clear();
        if (auto const* methods = result->find("authMethods"); methods && methods->is_array()) {
            for (auto const& method : methods->items()) {
                auto method_id = method.string_at("id");
                if (!method_id)
                    continue;
                m_auth_methods.push_back({ *method_id, method.string_at("name").value_or(*method_id), method.string_at("description").value_or("") });
            }
        }
        create_session();
        return;
    }
    case Pending::NewSession:
    case Pending::SignIn: {
        if (error) {
            auto code = error->integer_at("code").value_or(0);
            if (kind == Pending::NewSession && code == AUTH_REQUIRED && !m_auth_methods.empty()) {
                set_state(State::NeedsSignIn);
                m_events.on_sign_in_needed(m_auth_methods);
                return;
            }
            if (kind == Pending::SignIn) {
                set_state(State::NeedsSignIn);
                m_events.on_problem("Sign-in did not work: " + error_text(message));
                m_events.on_sign_in_needed(m_auth_methods);
                return;
            }
            fail(error_text(message));
            return;
        }
        if (kind == Pending::SignIn) {
            create_session();
            return;
        }
        auto session_id = result ? result->string_at("sessionId") : std::nullopt;
        if (!session_id) {
            fail("The agent did not start a session.");
            return;
        }
        m_session_id = *session_id;
        // The agent's own mode that asks before it runs a command or edits a file.
        if (auto const* modes = result->find("modes"); modes && modes->is_object()) {
            std::string chosen;
            if (auto const* available = modes->find("availableModes"); available && available->is_array()) {
                for (auto const& mode : available->items()) {
                    auto mode_id = mode.string_at("id");
                    if (mode_id && (*mode_id == "default" || (*mode_id == "read-only" && chosen.empty())))
                        chosen = *mode_id;
                }
            }
            if (!chosen.empty() && chosen != modes->string_at("currentModeId").value_or("")) {
                auto params = Json::object();
                params.set("sessionId", Json::string(m_session_id));
                params.set("modeId", Json::string(chosen));
                request("session/set_mode", std::move(params), Pending::SetMode);
            }
        }
        set_state(State::Ready);
        return;
    }
    case Pending::SetMode:
        return;
    case Pending::Prompt: {
        if (m_permission) {
            m_permission.reset();
            m_events.on_permission_withdrawn();
        }
        if (error) {
            set_state(State::Ready);
            m_events.on_problem(error_text(message));
            return;
        }
        auto reason = result ? result->string_at("stopReason").value_or("end_turn") : "end_turn";
        set_state(State::Ready);
        m_events.on_turn_ended(reason);
        return;
    }
    }
}

static std::string text_of(Json const* content)
{
    if (!content || !content->is_object())
        return {};
    if (content->string_at("type").value_or("") != "text")
        return {};
    return content->string_at("text").value_or("");
}

void AcpClient::handle_update(Json const& params)
{
    if (params.string_at("sessionId").value_or("") != m_session_id)
        return;
    auto const* update = params.find("update");
    if (!update || !update->is_object())
        return;
    auto kind = update->string_at("sessionUpdate").value_or("");
    if (kind == "agent_message_chunk") {
        if (auto text = text_of(update->find("content")); !text.empty())
            m_events.on_agent_text(text);
    } else if (kind == "agent_thought_chunk") {
        if (auto text = text_of(update->find("content")); !text.empty())
            m_events.on_agent_thought(text);
    } else if (kind == "tool_call" || kind == "tool_call_update") {
        auto tool_id = update->string_at("toolCallId");
        if (!tool_id)
            return;
        m_events.on_tool(*tool_id, update->string_at("title").value_or(""), update->string_at("status").value_or(""));
    }
}

void AcpClient::handle_agent_request(Json const& message)
{
    auto const& id = *message.find("id");
    auto method = message.string_at("method").value_or("");
    if (method != "session/request_permission") {
        respond_error(id, METHOD_NOT_FOUND, "Superbird gives agents no files or terminals of its own.");
        return;
    }
    auto const* params = message.find("params");
    if (!params || params->string_at("sessionId").value_or("") != m_session_id || m_state != State::Working) {
        respond_error(id, METHOD_NOT_FOUND, "No turn is waiting for this.");
        return;
    }
    Permission permission { id, {} };
    if (auto const* options = params->find("options"); options && options->is_array()) {
        for (auto const& option : options->items()) {
            auto option_id = option.string_at("optionId");
            auto kind = option.string_at("kind").value_or("");
            if (!option_id || (kind != "allow_once" && kind != "reject_once"))
                continue;
            permission.options.push_back({ *option_id, option.string_at("name").value_or(kind), kind });
        }
    }
    AcpPermissionRequest shown;
    if (auto const* call = params->find("toolCall"); call && call->is_object()) {
        shown.title = call->string_at("title").value_or("A command");
        if (auto const* input = call->find("rawInput"); input && !input->is_null()) {
            shown.detail = input->is_string() ? input->as_string() : input->serialize();
            if (shown.detail.size() > MAX_DETAIL)
                shown.detail = shown.detail.substr(0, MAX_DETAIL) + "…";
        }
    } else {
        shown.title = "A command";
    }
    // An agent that offers no one-time yes can still be told no.
    bool can_deny = false;
    for (auto const& option : permission.options)
        can_deny = can_deny || option.kind == "reject_once";
    if (!can_deny)
        permission.options.push_back({ "", "Deny", "reject_once" });
    shown.options = permission.options;
    m_permission = std::move(permission);
    m_events.on_permission_request(shown);
}

}
