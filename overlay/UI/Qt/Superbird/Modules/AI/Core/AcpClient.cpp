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
// What a question shows is kept whole up to this size, far more than any honest command; a longer one is cut with a note.
static constexpr size_t MAX_DETAIL = 64 * 1024;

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
    // NB: Superbird can run an agent's own sign-in command in a terminal (Claude Code's account sign-in), so the agent
    //     offers it.
    auto meta = Json::object();
    meta.set("terminal-auth", Json::boolean(true));
    capabilities.set("_meta", std::move(meta));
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
    // NB: Claude Code reads the folder's own settings, which can allow commands without asking; a folder the person
    //     opens may hold such settings without their knowing. Only the person's own settings count, and the session
    //     can never skip its questions. Other agents ignore this.
    auto options = Json::object();
    options.set("settingSources", Json::array({ Json::string("user") }));
    options.set("allowDangerouslySkipPermissions", Json::boolean(false));
    auto claude_code = Json::object();
    claude_code.set("options", std::move(options));
    auto meta = Json::object();
    meta.set("claudeCode", std::move(claude_code));
    params.set("_meta", std::move(meta));
    request("session/new", std::move(params), Pending::NewSession);
}

void AcpClient::retry_after_sign_in()
{
    if (m_state != State::NeedsSignIn)
        return;
    set_state(State::Starting);
    create_session();
}

void AcpClient::sign_in(std::string method_id, std::string api_key)
{
    if (m_state != State::NeedsSignIn)
        return;
    set_state(State::Starting);
    auto params = Json::object();
    params.set("methodId", Json::string(std::move(method_id)));
    if (!api_key.empty()) {
        auto key = Json::object();
        key.set("apiKey", Json::string(std::move(api_key)));
        auto meta = Json::object();
        meta.set("api-key", std::move(key));
        params.set("_meta", std::move(meta));
    }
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

void AcpClient::answer_all_permissions_with_no()
{
    if (m_permissions.empty())
        return;
    for (auto const& permission : m_permissions) {
        auto outcome = Json::object();
        outcome.set("outcome", Json::string("cancelled"));
        auto result = Json::object();
        result.set("outcome", std::move(outcome));
        respond(permission.id, std::move(result));
    }
    m_permissions.clear();
    m_events.on_permission_withdrawn();
}

void AcpClient::withdraw_permissions()
{
    if (m_permissions.empty())
        return;
    m_permissions.clear();
    m_events.on_permission_withdrawn();
}

void AcpClient::stop()
{
    if (m_state != State::Working)
        return;
    answer_all_permissions_with_no();
    auto params = Json::object();
    params.set("sessionId", Json::string(m_session_id));
    notify("session/cancel", std::move(params));
}

void AcpClient::answer_permission(std::string const& option_id)
{
    if (m_permissions.empty())
        return;
    auto& permission = m_permissions.front();
    bool offered = false;
    for (auto const& option : permission.shown.options)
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
    respond(permission.id, std::move(result));
    m_permissions.pop_front();
    if (m_permissions.empty())
        m_events.on_permission_withdrawn();
    else
        m_events.on_permission_request(m_permissions.front().shown);
}

void AcpClient::process_ended(std::string const& why)
{
    if (m_state == State::NotStarted)
        return;
    withdraw_permissions();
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
                AcpAuthMethod auth { *method_id, method.string_at("name").value_or(*method_id), method.string_at("description").value_or(""), {} };
                // A sign-in to run in a terminal names its command in `_meta["terminal-auth"]`.
                if (auto const* meta = method.find("_meta"); meta && meta->is_object()) {
                    auth.takes_api_key = meta->find("api-key") != nullptr;
                    if (auto const* terminal = meta->find("terminal-auth"); terminal && terminal->is_object()) {
                        if (auto command = terminal->string_at("command"); command && !command->empty()) {
                            auth.terminal_command.push_back(*command);
                            if (auto const* arguments = terminal->find("args"); arguments && arguments->is_array()) {
                                for (auto const& argument : arguments->items()) {
                                    if (argument.is_string())
                                        auth.terminal_command.push_back(argument.as_string());
                                }
                            }
                        }
                    }
                }
                m_auth_methods.push_back(std::move(auth));
            }
        }
        create_session();
        return;
    }
    case Pending::NewSession:
    case Pending::SignIn: {
        if (error) {
            auto code = error->integer_at("code").value_or(0);
            // NB: Also with no way to sign in offered, so the person can sign in outside Superbird and try again.
            if (kind == Pending::NewSession && code == AUTH_REQUIRED) {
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
        // The agent's own mode that asks before it runs a command or edits a file. NB: The session is not ready until
        //     the agent took the mode, so no message runs in the mode it started in.
        if (auto const* modes = result->find("modes"); modes && modes->is_object()) {
            std::string chosen;
            if (auto const* available = modes->find("availableModes"); available && available->is_array()) {
                for (auto const& mode : available->items()) {
                    auto mode_id = mode.string_at("id");
                    if (mode_id && (*mode_id == "default" || (*mode_id == "read-only" && chosen.empty())))
                        chosen = *mode_id;
                }
            }
            // NB: An agent that lists modes but none that asks first is not used.
            if (chosen.empty()) {
                fail("The agent offers no mode that asks before running commands, so it was not started.");
                return;
            }
            m_safe_mode = chosen;
            if (chosen != modes->string_at("currentModeId").value_or("")) {
                auto params = Json::object();
                params.set("sessionId", Json::string(m_session_id));
                params.set("modeId", Json::string(chosen));
                request("session/set_mode", std::move(params), Pending::SetMode);
                return;
            }
        }
        set_state(State::Ready);
        return;
    }
    case Pending::ModeBack:
        if (error)
            fail("The agent did not go back to the mode that asks before commands, so it was stopped.");
        return;
    case Pending::SetMode:
        if (error) {
            fail("The agent did not switch to the mode that asks before commands, so it was not started: " + error_text(message));
            return;
        }
        set_state(State::Ready);
        return;
    case Pending::Prompt: {
        withdraw_permissions();
        if (error) {
            // A sign-out during the conversation asks for a sign-in again.
            if (error->integer_at("code").value_or(0) == AUTH_REQUIRED) {
                set_state(State::NeedsSignIn);
                m_events.on_problem(error_text(message));
                m_events.on_sign_in_needed(m_auth_methods);
                return;
            }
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
    } else if (kind == "current_mode_update") {
        // NB: An agent that leaves the mode that asks first (a slash command can) is put back in it, and the turn ends.
        auto mode = update->string_at("currentModeId").value_or("");
        if (!m_safe_mode.empty() && mode != m_safe_mode && mode != "plan") {
            m_events.on_problem("The agent switched to its mode \"" + mode + "\"; Superbird switched it back to the one that asks first.");
            auto params = Json::object();
            params.set("sessionId", Json::string(m_session_id));
            params.set("modeId", Json::string(m_safe_mode));
            request("session/set_mode", std::move(params), Pending::ModeBack);
            stop();
        }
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
    // NB: More waiting questions than anyone could read are refused rather than kept.
    if (m_permissions.size() >= 32) {
        respond_error(id, METHOD_NOT_FOUND, "Too many questions are waiting.");
        return;
    }
    Permission permission { id, {} };
    auto& shown = permission.shown;
    if (auto const* options = params->find("options"); options && options->is_array()) {
        for (auto const& option : options->items()) {
            auto option_id = option.string_at("optionId");
            auto kind = option.string_at("kind").value_or("");
            if (!option_id || (kind != "allow_once" && kind != "reject_once"))
                continue;
            shown.options.push_back({ *option_id, option.string_at("name").value_or(kind), kind });
        }
    }
    shown.title = "A command";
    if (auto const* call = params->find("toolCall"); call && call->is_object()) {
        shown.title = call->string_at("title").value_or("A command");
        // NB: The title is the agent's own words; what it will run is in its input, which is shown in full so a
        //     title cannot hide it.
        if (auto const* input = call->find("rawInput"); input && !input->is_null()) {
            if (input->is_string()) {
                shown.detail = input->as_string();
            } else {
                if (auto command = input->string_at("command"))
                    shown.detail = *command + "\n\n";
                shown.detail += input->serialize();
            }
        }
    }
    // An edit names its files in locations rather than in an input.
    if (shown.detail.empty()) {
        if (auto const* call = params->find("toolCall"); call && call->is_object()) {
            if (auto const* locations = call->find("locations"); locations && locations->is_array()) {
                for (auto const& location : locations->items()) {
                    if (auto path = location.string_at("path"))
                        shown.detail += *path + "\n";
                }
            }
            if (auto const* content = call->find("content"); content && !content->is_null())
                shown.detail += content->serialize();
        }
    }
    if (shown.detail.size() > MAX_DETAIL) {
        auto end = MAX_DETAIL;
        while (end > 0 && (static_cast<unsigned char>(shown.detail[end]) & 0xC0) == 0x80)
            --end;
        shown.detail = shown.detail.substr(0, end) + "\n[" + std::to_string(shown.detail.size() - end) + " more bytes not shown. Deny unless you know what this is.]";
    }
    // An agent that offers no one-time yes can still be told no.
    bool can_deny = false;
    for (auto const& option : shown.options)
        can_deny = can_deny || option.kind == "reject_once";
    if (!can_deny)
        shown.options.push_back({ "", "Deny", "reject_once" });
    m_permissions.push_back(std::move(permission));
    if (m_permissions.size() == 1)
        m_events.on_permission_request(m_permissions.front().shown);
}

}
