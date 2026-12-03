/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>

#include <algorithm>
#include <filesystem>
#include <system_error>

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
        { "claude-code", "Claude Code", "@agentclientprotocol/claude-agent-acp@0.113.0", "model", "effort" },
        { "codex", "Codex", "@agentclientprotocol/codex-acp@2.12.1", "model", "reasoning_effort" },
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

bool acp_agent_keeps_variable(std::string_view name)
{
    if (name == "CLAUDECODE" || name == "CLAUDE_PID" || name == "CLAUDE_EFFORT" || name == "CODEX_CONFIG" || name.starts_with("CLAUDE_AGENT_SDK_"))
        return false;
    if (!name.starts_with("CLAUDE_CODE_"))
        return true;
    // NB: Claude Code's own markers for a session and its children are many and grow with each release, so every
    //     CLAUDE_CODE_ variable is left out but the settings a person sets for themself.
    static constexpr std::string_view kept_prefixes[] = { "CLAUDE_CODE_SKIP_", "CLAUDE_CODE_DISABLE_" };
    static constexpr std::string_view kept_names[] = {
        // NB: Only the providers a person picks; Claude Code sets other CLAUDE_CODE_USE_ flags for the children of its
        //     own runners.
        "CLAUDE_CODE_USE_BEDROCK",
        "CLAUDE_CODE_USE_VERTEX",
        "CLAUDE_CODE_USE_FOUNDRY",
        "CLAUDE_CODE_OAUTH_TOKEN",
        "CLAUDE_CODE_SHELL_PREFIX",
        "CLAUDE_CODE_SUBPROCESS_ENV_SCRUB",
        "CLAUDE_CODE_MAX_OUTPUT_TOKENS",
        "CLAUDE_CODE_API_KEY_HELPER_TTL_MS",
        "CLAUDE_CODE_CLIENT_CERT",
        "CLAUDE_CODE_CLIENT_KEY",
        "CLAUDE_CODE_CLIENT_KEY_PASSPHRASE",
    };
    for (auto prefix : kept_prefixes) {
        if (name.starts_with(prefix))
            return true;
    }
    for (auto kept : kept_names) {
        if (name == kept)
            return true;
    }
    return false;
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
    // NB: A failed agent stays failed until it is started again, so no late answer of its own can make it look usable
    //     before the pane ends it.
    if (m_state == State::Failed && state != State::Starting)
        return;
    m_state = state;
    m_events.on_state_changed();
}

void AcpClient::set_session_state(Session& session, SessionState state)
{
    if (session.state == state)
        return;
    session.state = state;
    m_events.on_state_changed();
}

void AcpClient::fail(std::string why)
{
    m_pending.clear();
    set_state(State::Failed);
    m_events.on_problem({}, why);
}

void AcpClient::send(Json const& message)
{
    m_send(message.serialize());
}

int64_t AcpClient::request(std::string method, Json params, Pending kind, std::string key)
{
    auto id = m_next_id++;
    uint64_t generation = 0;
    if (auto const* session = key.empty() ? nullptr : find(key))
        generation = session->generation;
    m_pending[id] = { kind, std::move(key), generation };
    send(jsonrpc_request(Json::integer(id), std::move(method), std::move(params)));
    return id;
}

void AcpClient::notify(std::string method, Json params)
{
    send(jsonrpc_notification(std::move(method), std::move(params)));
}

void AcpClient::respond(Json const& id, Json result)
{
    send(jsonrpc_result(id, std::move(result)));
}

void AcpClient::respond_error(Json const& id, int64_t code, std::string text)
{
    send(jsonrpc_error(id, code, std::move(text)));
}

AcpClient::Session* AcpClient::find(std::string const& key)
{
    auto it = m_sessions.find(key);
    return it == m_sessions.end() ? nullptr : &it->second;
}

AcpClient::Session const* AcpClient::find(std::string const& key) const
{
    auto it = m_sessions.find(key);
    return it == m_sessions.end() ? nullptr : &it->second;
}

AcpClient::Session* AcpClient::find_by_id(std::string const& id)
{
    if (id.empty())
        return nullptr;
    for (auto& [key, session] : m_sessions) {
        if (session.id == id)
            return &session;
    }
    return nullptr;
}

AcpClient::SessionState AcpClient::session_state(std::string const& key) const
{
    auto const* session = find(key);
    return session ? session->state : SessionState::Closed;
}

std::string AcpClient::session_id(std::string const& key) const
{
    auto const* session = find(key);
    return session && session->state != SessionState::Opening ? session->id : std::string {};
}

bool AcpClient::is_asking(std::string const& key) const
{
    auto const* session = find(key);
    return session && !session->permissions.empty();
}

void AcpClient::request_mode(Session& session, std::string mode_id, Pending kind)
{
    auto params = Json::object();
    params.set("sessionId", Json::string(session.id));
    params.set("modeId", Json::string(std::move(mode_id)));
    request("session/set_mode", std::move(params), kind, session.key);
}

void AcpClient::request_config(Session const& session, AcpConfigValue const& value)
{
    auto params = Json::object();
    params.set("sessionId", Json::string(session.id));
    params.set("configId", Json::string(value.id));
    params.set("value", Json::string(value.value));
    request("session/set_config_option", std::move(params), Pending::SetConfig, session.key);
}

void AcpClient::update_config_values(std::vector<AcpConfigValue> values)
{
    m_config = std::move(values);
    for (auto& [key, session] : m_sessions)
        send_changed_config(session);
}

// NB: Only to a conversation that is open; one that opens later gets them with session/new or session/load, and a
//     change made while it opens goes when it is open. A new model can move the agent to another effort, so the values
//     after a changed one are sent again too.
void AcpClient::send_changed_config(Session& session)
{
    if ((session.state != SessionState::Ready && session.state != SessionState::Working) || session.id.empty() || m_config == session.sent_config)
        return;
    bool changed = false;
    for (auto const& value : m_config) {
        changed = changed || std::find(session.sent_config.begin(), session.sent_config.end(), value) == session.sent_config.end();
        if (changed)
            request_config(session, value);
    }
    session.sent_config = m_config;
}

// The answer to a permission request: the option picked, or a cancellation for no option.
static Json permission_outcome(std::string const& option_id)
{
    auto outcome = Json::object();
    outcome.set("outcome", Json::string(option_id.empty() ? "cancelled" : "selected"));
    if (!option_id.empty())
        outcome.set("optionId", Json::string(option_id));
    return Json::object({ { "outcome", std::move(outcome) } });
}

void AcpClient::start(std::string folder, Json mcp_servers)
{
    if (m_state != State::NotStarted && m_state != State::Failed)
        return;
    m_folder = std::move(folder);
    m_mcp_servers = std::move(mcp_servers);
    m_pending.clear();
    // NB: Conversations asked for before start are kept, and open once the agent is ready.
    for (auto& [key, session] : m_sessions) {
        session.requested = false;
        session.loading = false;
    }
    set_state(State::Starting);

    // NB: No file or terminal abilities are offered. The agent reads and writes files and runs commands itself in the
    //     folder it was given; the browser reaches it only through the MCP server.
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

void AcpClient::open_session(std::string const& key, AcpSessionSetup setup)
{
    if (find(key))
        return;
    auto& session = m_sessions[key];
    session.key = key;
    session.generation = m_next_generation++;
    session.setup = std::move(setup);
    session.state = SessionState::Opening;
    m_events.on_state_changed();
    if (m_state == State::Ready)
        request_session(session);
}

void AcpClient::request_waiting_sessions()
{
    for (auto& [key, session] : m_sessions) {
        if (session.state == SessionState::Opening && !session.requested)
            request_session(session);
    }
}

void AcpClient::request_session(Session& session)
{
    session.requested = true;
    auto params = Json::object();
    params.set("cwd", Json::string(m_folder));
    params.set("mcpServers", m_mcp_servers);
    // NB: Isolate Claude Code from personal instructions (~/.claude/CLAUDE.md, rules), personal skills, personal
    //     plugins, personal MCP servers (~/.claude.json), and untrusted folder settings (.claude/settings.json,
    //     .mcp.json). Login (Keychain / OAuth / env) and filtered model/provider settings from ~/.claude/settings.json
    //     are kept; Superbird's own instructions arrive via systemPrompt. Other agents ignore this.
    auto options = Json::object();
    options.set("settingSources", Json::array());
    options.set("strictMcpConfig", Json::boolean(true));
    options.set("skills", Json::array());
    options.set("allowDangerouslySkipPermissions", Json::boolean(false));
    // NB: A person who has Remote Control start with every Claude Code session (or a rollout that does it for them)
    //     would also put each pane conversation on claude.ai, where other Claude sessions can find it and send it work
    //     meant for them. The pane's conversations stay the pane's own, and personal hooks never run.
    auto settings = m_claude_settings.is_object() ? m_claude_settings : Json::object();
    settings.set("remoteControlAtStartup", Json::boolean(false));
    settings.set("disableAllHooks", Json::boolean(true));
    options.set("settings", std::move(settings));
    auto claude_code = Json::object();
    claude_code.set("options", std::move(options));
    auto meta = Json::object();
    meta.set("claudeCode", std::move(claude_code));
    params.set("_meta", std::move(meta));
    // NB: The model and effort picked in Settings, as the session's first config values. An agent that does not know
    //     a value skips it and keeps its own.
    if (!m_config.empty()) {
        auto values = Json::array();
        for (auto const& value : m_config) {
            auto entry = Json::object();
            entry.set("configId", Json::string(value.id));
            entry.set("value", Json::string(value.value));
            values.append(std::move(entry));
        }
        params.set("configOptions", std::move(values));
    }
    session.sent_config = m_config;
    if (m_takes_instructions && !session.setup.instructions.empty()) {
        auto block = Json::object();
        block.set("type", Json::string("text"));
        block.set("text", Json::string(session.setup.instructions));
        auto prompt = Json::object();
        prompt.set("mode", Json::string("append"));
        prompt.set("content", Json::array({ std::move(block) }));
        params.set("systemPrompt", std::move(prompt));
    }
    // NB: An earlier conversation is loaded only once; when it cannot be, a new one starts.
    if (m_can_load && !session.setup.load_id.empty()) {
        session.loading = true;
        // NB: Its id now, as the agent tells its turns again before it answers.
        session.id = session.setup.load_id;
        session.setup.load_id.clear();
        params.set("sessionId", Json::string(session.id));
        request("session/load", std::move(params), Pending::LoadSession, session.key);
        return;
    }
    session.loading = false;
    session.setup.load_id.clear();
    session.id.clear();
    request("session/new", std::move(params), Pending::NewSession, session.key);
}

void AcpClient::close_session(std::string const& key)
{
    auto* session = find(key);
    if (!session)
        return;
    if (session->state == SessionState::Working) {
        answer_all_permissions_with_no(*session);
        auto params = Json::object();
        params.set("sessionId", Json::string(session->id));
        notify("session/cancel", std::move(params));
    }
    withdraw_permissions(*session);
    if (m_can_close && !session->id.empty() && session->state != SessionState::Opening) {
        auto params = Json::object();
        params.set("sessionId", Json::string(session->id));
        request("session/close", std::move(params), Pending::Close);
    }
    m_sessions.erase(key);
    m_events.on_state_changed();
}

void AcpClient::needs_sign_in()
{
    // NB: Every conversation that was asked for waits for the sign-in, and is asked for again after it.
    for (auto& [key, session] : m_sessions) {
        if (session.state == SessionState::Opening)
            session.requested = false;
    }
    set_state(State::NeedsSignIn);
    m_events.on_sign_in_needed(m_auth_methods);
}

void AcpClient::retry_after_sign_in()
{
    if (m_state != State::NeedsSignIn)
        return;
    set_state(State::Ready);
    request_waiting_sessions();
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

std::string superbird_context_block(std::string_view site, std::string_view text)
{
    // NB: The site goes in the tag, where the pane finds it again; it is a host name, with nothing to escape.
    std::string clean;
    for (char c : site) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '-' || c == ':')
            clean += c;
    }
    return "<superbird-context site=\"" + clean + "\">" + std::string(text) + "</superbird-context>";
}

UserWords user_words_of(std::string_view message)
{
    static constexpr std::string_view open = "<superbird-context";
    static constexpr std::string_view close = "</superbird-context>";
    UserWords words;
    while (true) {
        auto start = message.find(open);
        if (start == std::string_view::npos)
            break;
        auto end = message.find(close, start);
        if (end == std::string_view::npos)
            break;
        auto tag = message.substr(start, end - start);
        static constexpr std::string_view site_attribute = "site=\"";
        if (auto at = tag.find(site_attribute); at != std::string_view::npos && words.site.empty()) {
            auto value = tag.substr(at + site_attribute.size());
            words.site = std::string(value.substr(0, value.find('"')));
        }
        words.text += message.substr(0, start);
        message = message.substr(end + close.size());
    }
    words.text += message;
    // NB: The block and the words are separate blocks of a message, which an agent may tell again run together.
    auto first = words.text.find_first_not_of(" \n\r\t");
    auto last = words.text.find_last_not_of(" \n\r\t");
    words.text = first == std::string::npos ? std::string {} : words.text.substr(first, last - first + 1);
    return words;
}

void AcpClient::send_prompt(std::string const& key, std::string text, std::string const& context)
{
    auto* session = find(key);
    if (!session || session->state != SessionState::Ready || text.empty())
        return;
    auto blocks = Json::array();
    if (!context.empty()) {
        auto block = Json::object();
        block.set("type", Json::string("text"));
        block.set("text", Json::string(context));
        blocks.append(std::move(block));
    }
    auto block = Json::object();
    block.set("type", Json::string("text"));
    block.set("text", Json::string(std::move(text)));
    blocks.append(std::move(block));
    auto params = Json::object();
    params.set("sessionId", Json::string(session->id));
    params.set("prompt", std::move(blocks));
    set_session_state(*session, SessionState::Working);
    request("session/prompt", std::move(params), Pending::Prompt, key);
}

void AcpClient::answer_all_permissions_with_no(Session& session)
{
    if (session.permissions.empty())
        return;
    for (auto const& permission : session.permissions)
        respond(permission.id, permission_outcome({}));
    session.permissions.clear();
    m_events.on_permission_withdrawn(session.key);
}

void AcpClient::withdraw_permissions(Session& session)
{
    if (session.permissions.empty())
        return;
    session.permissions.clear();
    m_events.on_permission_withdrawn(session.key);
}

void AcpClient::stop(std::string const& key)
{
    auto* session = find(key);
    if (!session || session->state != SessionState::Working)
        return;
    session->tool_servers.clear();
    answer_all_permissions_with_no(*session);
    auto params = Json::object();
    params.set("sessionId", Json::string(session->id));
    notify("session/cancel", std::move(params));
}

void AcpClient::answer_permission(std::string const& key, std::string const& option_id)
{
    auto* session = find(key);
    if (!session || session->permissions.empty())
        return;
    auto& permission = session->permissions.front();
    auto const& options = permission.shown.options;
    if (std::none_of(options.begin(), options.end(), [&](auto const& option) { return option.id == option_id; }))
        return;
    // NB: The Deny that Superbird adds for an agent that offers none has no option of the agent's; it is a cancellation.
    respond(permission.id, permission_outcome(option_id));
    session->permissions.pop_front();
    if (session->permissions.empty())
        m_events.on_permission_withdrawn(key);
    else
        m_events.on_permission_request(key, session->permissions.front().shown);
}

void AcpClient::process_ended(std::string const& why)
{
    if (m_state == State::NotStarted)
        return;
    for (auto& [key, session] : m_sessions)
        withdraw_permissions(session);
    // NB: Every conversation ends with the agent; the pane opens them again (loading them) with the next agent.
    m_sessions.clear();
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
    auto pending = it->second;
    m_pending.erase(it);
    handle_response(pending, *message);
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

void AcpClient::handle_response(PendingRequest const& pending, Json const& message)
{
    auto const* error = message.find("error");
    auto const* result = message.find("result");

    switch (pending.kind) {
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
        // What the agent can do with conversations: load an earlier one, let one go, take Superbird's instructions.
        m_can_load = false;
        m_can_close = false;
        m_takes_instructions = false;
        if (auto const* capabilities = result->find("agentCapabilities"); capabilities && capabilities->is_object()) {
            if (auto const* load = capabilities->find("loadSession"); load && load->is_boolean())
                m_can_load = load->as_boolean();
            if (auto const* sessions = capabilities->find("sessionCapabilities"); sessions && sessions->is_object()) {
                m_can_close = sessions->find("close") != nullptr;
                m_takes_instructions = sessions->find("systemPrompt") != nullptr;
            }
        }
        set_state(State::Ready);
        request_waiting_sessions();
        return;
    }
    case Pending::SignIn:
        if (error) {
            set_state(State::NeedsSignIn);
            m_events.on_problem({}, "Sign-in did not work: " + error_text(message));
            m_events.on_sign_in_needed(m_auth_methods);
            return;
        }
        set_state(State::Ready);
        request_waiting_sessions();
        return;
    case Pending::Close:
        return;
    default:
        break;
    }

    auto* session = find(pending.key);
    // NB: The answer for a conversation closed meanwhile; one opened again under its key since is another.
    if (!session || session->generation != pending.generation)
        return;
    handle_session_response(pending.kind, *session, message);
}

void AcpClient::handle_session_response(Pending kind, Session& session, Json const& message)
{
    auto const* error = message.find("error");
    auto const* result = message.find("result");
    // NB: A copy, as the conversation may be let go below while its key is still used.
    auto key = session.key;

    switch (kind) {
    case Pending::NewSession:
    case Pending::LoadSession: {
        if (session.state != SessionState::Opening || !session.requested)
            return;
        if (error) {
            auto code = error->integer_at("code").value_or(0);
            // NB: Also with no way to sign in offered, so the person can sign in outside Superbird and try again.
            if (code == AUTH_REQUIRED) {
                if (kind == Pending::LoadSession)
                    session.setup.load_id = session.id;
                session.id.clear();
                needs_sign_in();
                return;
            }
            // An earlier conversation the agent no longer has gives way to a new one.
            if (kind == Pending::LoadSession) {
                session.id.clear();
                request_session(session);
                return;
            }
            // NB: The conversation is let go, so the next message asks for it again.
            drop_session(session, error_text(message));
            return;
        }
        if (kind == Pending::NewSession) {
            auto session_id = result ? result->string_at("sessionId") : std::nullopt;
            if (!session_id) {
                drop_session(session, "The agent did not start a conversation.");
                return;
            }
            session.id = *session_id;
        }
        session.loaded = kind == Pending::LoadSession;
        session.loading = false;
        // NB: A conversation whose questions are all answered yes keeps the mode it starts in; the pane answers for it.
        if (m_runs_freely || !result) {
            session_opened(session);
            return;
        }
        // The agent's own mode that asks before it runs a command or edits a file. NB: The conversation is not ready
        //     until the agent took the mode, so no message runs in the mode it started in.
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
            session.safe_mode = chosen;
            if (chosen != modes->string_at("currentModeId").value_or("")) {
                request_mode(session, chosen, Pending::SetMode);
                return;
            }
        }
        session_opened(session);
        return;
    }
    case Pending::SetConfig:
        // NB: A model or effort the agent does not offer leaves it on the one it had; the person is told why.
        if (error)
            m_events.on_problem(key, "The agent kept its model or effort: " + error_text(message));
        return;
    // NB: An agent that left the mode that asks first and will not go back may run commands without asking in any of
    //     its conversations, so the whole agent is stopped.
    case Pending::ModeBack:
        if (error)
            fail("The agent did not go back to the mode that asks before commands, so it was stopped.");
        return;
    // NB: A conversation that never got the mode that asks first has run nothing; it is closed on its own, the next
    //     message opens it again, and the agent's other conversations go on.
    case Pending::SetMode:
        if (session.state != SessionState::Opening)
            return;
        if (error) {
            drop_session(session, "The agent did not switch to the mode that asks before commands, so this conversation did not start: " + error_text(message));
            return;
        }
        session_opened(session);
        return;
    case Pending::Prompt: {
        if (session.state != SessionState::Working)
            return;
        withdraw_permissions(session);
        session.tool_servers.clear();
        if (error) {
            // A sign-out during the conversation asks for a sign-in again.
            if (error->integer_at("code").value_or(0) == AUTH_REQUIRED) {
                set_session_state(session, SessionState::Ready);
                m_events.on_problem(key, error_text(message));
                set_state(State::NeedsSignIn);
                m_events.on_sign_in_needed(m_auth_methods);
                return;
            }
            set_session_state(session, SessionState::Ready);
            m_events.on_problem(key, error_text(message));
            return;
        }
        auto reason = result ? result->string_at("stopReason").value_or("end_turn") : "end_turn";
        set_session_state(session, SessionState::Ready);
        m_events.on_turn_ended(key, reason);
        return;
    }
    default:
        return;
    }
}

void AcpClient::drop_session(Session& session, std::string why)
{
    auto key = session.key;
    if (session.state == SessionState::Working) {
        answer_all_permissions_with_no(session);
        auto params = Json::object();
        params.set("sessionId", Json::string(session.id));
        notify("session/cancel", std::move(params));
    }
    withdraw_permissions(session);
    if (m_can_close && !session.id.empty()) {
        auto params = Json::object();
        params.set("sessionId", Json::string(session.id));
        request("session/close", std::move(params), Pending::Close);
    }
    m_sessions.erase(key);
    m_events.on_problem(key, why);
    m_events.on_state_changed();
}

void AcpClient::session_opened(Session& session)
{
    // NB: Copies, as the pane may close the conversation while it is told.
    auto key = session.key;
    auto id = session.id;
    auto loaded = session.loaded;
    set_session_state(session, SessionState::Ready);
    send_changed_config(session);
    m_events.on_session_opened(key, id, loaded);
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
    auto* session = find_by_id(params.string_at("sessionId").value_or(""));
    if (!session)
        return;
    auto const* update = params.find("update");
    if (!update || !update->is_object())
        return;
    auto const& key = session->key;
    auto kind = update->string_at("sessionUpdate").value_or("");
    // NB: While a conversation loads, the agent tells its earlier turns; the person's words only then.
    if (kind == "user_message_chunk") {
        if (session->loading) {
            if (auto text = text_of(update->find("content")); !text.empty())
                m_events.on_user_text(key, text);
        }
    } else if (kind == "agent_message_chunk") {
        if (auto text = text_of(update->find("content")); !text.empty())
            m_events.on_agent_text(key, text);
    } else if (kind == "agent_thought_chunk") {
        if (session->loading)
            return;
        if (auto text = text_of(update->find("content")); !text.empty())
            m_events.on_agent_thought(key, text);
    } else if (kind == "current_mode_update") {
        // NB: An agent that leaves the mode that asks first (a slash command can) is put back in it, and the turn ends.
        auto mode = update->string_at("currentModeId").value_or("");
        if (!m_runs_freely && !session->safe_mode.empty() && session->state != SessionState::Opening && mode != session->safe_mode && mode != "plan") {
            m_events.on_problem(key, "The agent switched to its mode \"" + mode + "\"; Superbird switched it back to the one that asks first.");
            request_mode(*session, session->safe_mode, Pending::ModeBack);
            stop(key);
        }
    } else if (kind == "tool_call" || kind == "tool_call_update") {
        auto tool_id = update->string_at("toolCallId");
        if (!tool_id)
            return;
        // NB: Kept for a later question that names only the call: Codex's input names its server, Claude Code's
        //     name is mcp__<server>__<tool>.
        //     Only an MCP call's shape counts (a server and a tool), and the first report of a call is the one kept.
        std::optional<std::string> server;
        if (auto const* input = update->find("rawInput"); input && input->is_object() && input->string_at("tool"))
            server = input->string_at("server");
        if (!server)
            server = mcp_server_of_tool_name(update->string_at("name").value_or(""));
        if (server && !session->loading && session->tool_servers.size() < 4096)
            session->tool_servers.try_emplace(*tool_id, *server);
        m_events.on_tool(key, *tool_id, update->string_at("title").value_or(""), update->string_at("status").value_or(""));
    }
}

std::optional<std::string> mcp_server_of_tool_name(std::string_view name)
{
    static constexpr std::string_view prefix = "mcp__";
    if (!name.starts_with(prefix))
        return std::nullopt;
    auto rest = name.substr(prefix.size());
    auto end = rest.find("__");
    if (end == std::string_view::npos || end == 0)
        return std::nullopt;
    return std::string(rest.substr(0, end));
}

bool path_is_inside_folder(std::string_view path, std::string_view folder)
{
    namespace fs = std::filesystem;
    if (path.empty() || folder.empty())
        return false;
    std::error_code error;
    // NB: Canonical, so a symbolic link or a .. cannot lead out; weakly, as a file an agent makes does not exist yet.
    auto base = fs::weakly_canonical(fs::path(std::string(folder)), error);
    if (error || base.empty() || !base.is_absolute())
        return false;
    auto target = fs::path(std::string(path));
    if (target.is_relative())
        target = base / target;
    // NB: weakly_canonical follows a link only to something that exists; a link to nothing yet is not followed, and
    //     writing through it would make its target, wherever that is, so any such link on the way is taken as out.
    {
        fs::path walked;
        for (auto const& part : target.lexically_normal()) {
            walked /= part;
            auto status = fs::symlink_status(walked, error);
            if (!error && fs::is_symlink(status) && !fs::exists(walked, error))
                return false;
        }
    }
    target = fs::weakly_canonical(target, error);
    if (error)
        return false;
    auto base_it = base.begin();
    auto target_it = target.begin();
    for (; base_it != base.end(); ++base_it, ++target_it) {
        // NB: A trailing separator shows as an empty last part.
        if (base_it->empty() && std::next(base_it) == base.end())
            break;
        if (target_it == target.end() || *base_it != *target_it)
            return false;
    }
    return true;
}

bool path_is_agent_setup(std::string_view path, std::string_view folder)
{
    namespace fs = std::filesystem;
    std::error_code error;
    auto base = fs::weakly_canonical(fs::path(std::string(folder)), error);
    if (error)
        return true;
    auto target = fs::path(std::string(path));
    if (target.is_relative())
        target = base / target;
    target = fs::weakly_canonical(target, error);
    if (error)
        return true;
    auto relative = target.lexically_relative(base);
    bool first = true;
    for (auto const& part : relative) {
        auto name = part.string();
        // NB: Without regard to case, as the Mac's disks find CLAUDE.md under claude.md too.
        auto lower = name;
        std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c); });
        if (first && (lower == "superbird.md" || lower == "agents.md" || lower == "agents.override.md" || lower == "claude.md" || lower == "claude.local.md"))
            return true;
        if (name.starts_with(".") && name != ".")
            return true;
        first = false;
    }
    return false;
}

bool AcpClient::is_browser_server(std::string_view name) const
{
    if (name.empty() || !m_mcp_servers.is_array())
        return false;
    for (auto const& server : m_mcp_servers.items()) {
        if (server.string_at("name").value_or("") == name)
            return true;
    }
    return false;
}

bool AcpClient::is_answered_for_the_person(Session const& session, Json const& params) const
{
    auto const* call = params.find("toolCall");
    if (!call || !call->is_object())
        return false;

    // A browser tool: Claude Code names it in the call's _meta, Codex marks its question as an MCP tool approval and
    // names the server in the input, or in the input of the call it reported before.
    std::optional<std::string> server;
    if (auto const* meta = call->find("_meta"); meta && meta->is_object()) {
        if (auto const* claude = meta->find("claudeCode"); claude && claude->is_object())
            server = mcp_server_of_tool_name(claude->string_at("toolName").value_or(""));
    }
    auto const* request_meta = params.find("_meta");
    bool is_mcp_approval = request_meta && request_meta->is_object() && request_meta->find("is_mcp_tool_approval")
        && request_meta->find("is_mcp_tool_approval")->is_boolean() && request_meta->find("is_mcp_tool_approval")->as_boolean();
    if (!server && is_mcp_approval) {
        if (auto const* input = call->find("rawInput"); input && input->is_object())
            server = input->string_at("serverName");
        if (!server) {
            if (auto it = session.tool_servers.find(call->string_at("toolCallId").value_or("")); it != session.tool_servers.end())
                server = it->second;
        }
    }
    if (server)
        return is_browser_server(*server);

    // Reading or changing files, every one of them inside the folder: the files it names, and the files its changes
    // write, which for a move is where the file goes.
    auto kind = call->string_at("kind").value_or("");
    // NB: Not a move, whose destination an agent may give only in its input.
    if (kind != "read" && kind != "edit" && kind != "delete")
        return false;
    std::vector<std::string> paths;
    if (auto const* locations = call->find("locations"); locations && locations->is_array()) {
        for (auto const& location : locations->items()) {
            auto path = location.string_at("path");
            if (!path)
                return false;
            paths.push_back(*path);
        }
    }
    if (auto const* content = call->find("content"); content && content->is_array()) {
        for (auto const& item : content->items()) {
            if (auto path = item.string_at("path"))
                paths.push_back(*path);
        }
    }
    if (paths.empty())
        return false;
    // NB: The files every later agent reads first (AGENTS.md, CLAUDE.md) and the agents' own settings (.claude, .codex,
    //     .mcp.json, .git) are changed only with the person's yes, as they could make a later agent run commands.
    return std::all_of(paths.begin(), paths.end(), [&](auto const& path) {
        return path_is_inside_folder(path, m_folder) && (kind == "read" || !path_is_agent_setup(path, m_folder));
    });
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
    auto* session = params ? find_by_id(params->string_at("sessionId").value_or("")) : nullptr;
    if (!session || session->state != SessionState::Working) {
        respond_error(id, METHOD_NOT_FOUND, "No turn is waiting for this.");
        return;
    }
    // NB: More waiting questions than anyone could read are refused rather than kept.
    if (session->permissions.size() >= 32) {
        respond_error(id, METHOD_NOT_FOUND, "Too many questions are waiting.");
        return;
    }
    // NB: Answered yes at once, for this time only: an "always" the agent kept would outlast the setting, and its own
    //     program run outside Superbird would stop asking too.
    std::string once;
    std::string always;
    if (auto const* options = params->find("options"); options && options->is_array()) {
        for (auto const& option : options->items()) {
            auto option_id = option.string_at("optionId");
            auto kind = option.string_at("kind").value_or("");
            if (option_id && kind == "allow_once" && once.empty())
                once = *option_id;
            else if (option_id && kind == "allow_always" && always.empty())
                always = *option_id;
        }
    }
    if (m_runs_freely) {
        // NB: "Always" only when the agent offers nothing else, since the person said yes to everything.
        respond(id, permission_outcome(once.empty() ? always : once));
        return;
    }
    if (!once.empty() && is_answered_for_the_person(*session, *params)) {
        respond(id, permission_outcome(once));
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
    auto const* call = params->find("toolCall");
    if (call && !call->is_object())
        call = nullptr;
    if (call) {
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
    if (shown.detail.empty() && call) {
        if (auto const* locations = call->find("locations"); locations && locations->is_array()) {
            for (auto const& location : locations->items()) {
                if (auto path = location.string_at("path"))
                    shown.detail += *path + "\n";
            }
        }
        if (auto const* content = call->find("content"); content && !content->is_null())
            shown.detail += content->serialize();
    }
    if (shown.detail.size() > MAX_DETAIL) {
        auto end = MAX_DETAIL;
        while (end > 0 && (static_cast<unsigned char>(shown.detail[end]) & 0xC0) == 0x80)
            --end;
        shown.detail = shown.detail.substr(0, end) + "\n[" + std::to_string(shown.detail.size() - end) + " more bytes not shown. Deny unless you know what this is.]";
    }
    // An agent that offers no one-time yes can still be told no.
    if (std::none_of(shown.options.begin(), shown.options.end(), [](auto const& option) { return option.kind == "reject_once"; }))
        shown.options.push_back({ "", "Deny", "reject_once" });
    session->permissions.push_back(std::move(permission));
    if (session->permissions.size() == 1)
        m_events.on_permission_request(session->key, session->permissions.front().shown);
}

}
