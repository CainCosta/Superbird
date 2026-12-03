/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// An AI agent the side pane can run, through the adapter that speaks the Agent Client Protocol for it. The agent keeps
// its own sign-in (Sign in with ChatGPT, an API key, a Claude account); Superbird holds none of them.
struct AcpAgent {
    std::string_view id;
    std::string_view name;
    // The npm package of the adapter, pinned to a version, which npx fetches the first time.
    std::string_view package;
    // The ids of the adapter's session config options for the model and for how hard it thinks.
    std::string_view model_config_id;
    std::string_view effort_config_id;
};

// A value for one of a session's config options (the model, the effort), by the option's id.
struct AcpConfigValue {
    std::string id;
    std::string value;

    bool operator==(AcpConfigValue const&) const = default;
};

std::vector<AcpAgent> const& acp_agents();
AcpAgent const* find_acp_agent(std::string_view id);
// The program and arguments that start the adapter, to be run through the person's shell so that a Node.js from
// Homebrew or nvm is found.
std::vector<std::string> acp_launch_arguments(AcpAgent const&);
// Whether the adapter keeps an environment variable that Superbird itself was started with. A Superbird started from
// inside a Claude Code session (a terminal, or Claude's own desktop app) carries that session's markers, and an agent
// that inherits them runs as its child, tied to that session and its tools; those are left out. The person's own
// setup (which provider, sign-in token, shell wrapper, opt-outs) is kept.
bool acp_agent_keeps_variable(std::string_view name);

// The MCP server of a Claude Code tool name, mcp__<server>__<tool>; nothing for any other name.
std::optional<std::string> mcp_server_of_tool_name(std::string_view);

// Whether `path` (absolute, or relative to `folder`) is in `folder` or one of its folders, once symbolic links and .. are
// followed, so neither can lead out of it. A file that does not exist yet is judged by the folders it would be in.
bool path_is_inside_folder(std::string_view path, std::string_view folder);

// Whether `path`, in `folder`, is one an agent's setup comes from: SUPERBIRD.md, AGENTS.md or CLAUDE.md at the top of
// the folder, or anything under a name that starts with a dot (.claude, .codex, .mcp.json, .git). True when it cannot
// be told.
bool path_is_agent_setup(std::string_view path, std::string_view folder);

struct AcpAuthMethod {
    std::string id;
    std::string name;
    std::string description;
    // For a sign-in that runs in a terminal (Claude's), the program and arguments to run there; empty for one the agent
    // does itself.
    std::vector<std::string> terminal_command;
    // Whether the agent takes an API key with this sign-in (Codex's).
    bool takes_api_key { false };
};

struct AcpPermissionOption {
    std::string id;
    std::string name;
    // "allow_once", "allow_always", "reject_once" or "reject_always", as the agent names them.
    std::string kind;
};

// What an agent asks before it runs a command, edits a file or uses a tool.
struct AcpPermissionRequest {
    std::string title;
    // Everything the agent says it will do, in full: the command when it names one, then all it sent. Shown as written.
    std::string detail;
    // Only the choices for this one command: the pane never offers "always", so every command asks first while the
    // person is asked at all.
    std::vector<AcpPermissionOption> options;
};

// What an agent reports. Most of it is about one of its conversations, named by the key the pane opened it with (a
// site); an empty key is the agent as a whole.
class AcpEvents {
public:
    virtual ~AcpEvents() = default;
    // The agent, or one of its conversations, changed state.
    virtual void on_state_changed() = 0;
    // The agent needs the person to pick how to sign in; each method is something the agent itself offers. The list
    // is empty when the agent offers none, and the person signs in outside Superbird and tries again.
    virtual void on_sign_in_needed(std::vector<AcpAuthMethod> const&) = 0;
    // A conversation is open. `loaded` is whether it is the earlier one asked for, whose turns were just told again
    // (on_user_text, on_agent_text, on_tool), rather than a new one.
    virtual void on_session_opened(std::string const& key, std::string const& session_id, bool loaded) = 0;
    // What the person wrote in an earlier turn, as the agent tells a loaded conversation again. Each starts a turn.
    virtual void on_user_text(std::string const& key, std::string const&) = 0;
    virtual void on_agent_text(std::string const& key, std::string const&) = 0;
    virtual void on_agent_thought(std::string const& key, std::string const&) = 0;
    virtual void on_tool(std::string const& key, std::string const& id, std::string const& title, std::string const& status) = 0;
    virtual void on_permission_request(std::string const& key, AcpPermissionRequest const&) = 0;
    // No request is waiting any more, because the agent ended the turn or the person stopped it.
    virtual void on_permission_withdrawn(std::string const& key) = 0;
    virtual void on_turn_ended(std::string const& key, std::string const& stop_reason) = 0;
    virtual void on_problem(std::string const& key, std::string const&) = 0;
};

// How a conversation starts.
struct AcpSessionSetup {
    // An earlier conversation of the agent's to go on with, when the agent can load one; a new one starts when it
    // cannot or when the agent no longer has it.
    std::string load_id;
    // Added to the agent's own instructions, when the agent takes instructions from Superbird.
    std::string instructions;
};

// The agent: the Agent Client Protocol over JSON-RPC, a line at a time, with any number of conversations at once (one
// per site in the pane), each by a key the pane picks. It knows nothing of processes or windows; the pane starts the
// adapter, feeds this its lines and shows what it reports.
class AcpClient {
public:
    // The agent as a whole.
    enum class State : uint8_t {
        NotStarted,
        Starting,
        NeedsSignIn,
        Ready,
        Failed,
    };
    // One conversation.
    enum class SessionState : uint8_t {
        Closed,
        Opening,
        Ready,
        Working,
    };

    AcpClient(AcpEvents&, std::function<void(std::string)> send_line);

    State state() const { return m_state; }

    // Whether the agent runs commands without asking. Off by default: each conversation is kept in the agent's mode
    // that asks first, and its questions go to the person, except those about the browser (the MCP servers given to
    // start()) and about reading or changing files inside the folder given to start(), which are answered yes for that
    // once. On: every question is answered yes at once, and the pane only shows what the agent did. Set before start().
    void set_runs_freely(bool runs_freely) { m_runs_freely = runs_freely; }
    bool runs_freely() const { return m_runs_freely; }

    // The model and effort each conversation starts with, in order (the model first, as it decides which efforts there
    // are). An option left out keeps the agent's own default. An agent that does not offer a value goes on with its own.
    void set_config_values(std::vector<AcpConfigValue> values) { m_config = std::move(values); }
    std::vector<AcpConfigValue> const& config_values() const { return m_config; }
    // Changes the values while conversations are open: each one that changed is sent to each of them. Conversations
    // opened later start with them.
    void update_config_values(std::vector<AcpConfigValue>);

    // Inline Claude Code settings (login, model and provider keys filtered from ~/.claude/settings.json) sent on
    // session/new and session/load while settingSources is [] for isolation. Remote Control and hooks are always off.
    void set_claude_settings(Json settings) { m_claude_settings = std::move(settings); }

    // Starts the agent: it works in `folder` and reaches the browser through the MCP servers listed. Conversations
    // asked for before it is ready open once it is.
    void start(std::string folder, Json mcp_servers);
    void receive_line(std::string_view);
    // `api_key`, when not empty, goes to the agent with a sign-in that takes one.
    void sign_in(std::string method_id, std::string api_key = {});
    // After the person signed in outside Superbird (in a terminal), opens the conversations that waited.
    void retry_after_sign_in();
    // The adapter process ended; every conversation with it.
    void process_ended(std::string const& why);

    // Whether the agent can go on with an earlier conversation (session/load).
    bool can_load_sessions() const { return m_can_load; }

    // Opens a conversation under `key`, unless one is open or opening under it.
    void open_session(std::string const& key, AcpSessionSetup);
    // Ends the conversation under `key`: its turn is stopped and the agent lets it go. The agent keeps what it saved
    // of it, so it can be loaded again.
    void close_session(std::string const& key);
    SessionState session_state(std::string const& key) const;
    // The agent's id of the conversation, once it is open.
    std::string session_id(std::string const& key) const;
    // Sends the person's message. `context`, when not empty, goes before it as a block of its own, marked as Superbird's
    // (superbird_context_block), for the agent to read and the pane to leave out when the conversation is told again.
    void send_prompt(std::string const& key, std::string text, std::string const& context = {});
    // Ends the turn, and answers a waiting question with no.
    void stop(std::string const& key);
    // `option_id` is one of the options of the request shown, the oldest waiting. The next one is shown after it.
    void answer_permission(std::string const& key, std::string const& option_id);
    bool is_asking(std::string const& key) const;

private:
    enum class Pending : uint8_t { Initialize,
        NewSession,
        LoadSession,
        SignIn,
        SetMode,
        ModeBack,
        SetConfig,
        Prompt,
        Close };

    struct Permission {
        Json id;
        AcpPermissionRequest shown;
    };
    struct Session {
        std::string key;
        // Tells this conversation apart from earlier ones of the same key, whose answers may still come.
        uint64_t generation { 0 };
        AcpSessionSetup setup;
        SessionState state { SessionState::Opening };
        std::string id;
        // Whether its session/new or session/load is on its way; one that is not waits for the agent to be ready.
        bool requested { false };
        // Whether the earlier conversation is being loaded, and whether it was.
        bool loading { false };
        bool loaded { false };
        // The mode that asks first, which the conversation is kept in unless the agent runs freely.
        std::string safe_mode;
        // The config values the conversation was last given, with session/new or session/load, or
        // session/set_config_option.
        std::vector<AcpConfigValue> sent_config;
        // The MCP server each tool call of the turn uses, by its id, for a question that names only the call.
        std::map<std::string, std::string> tool_servers;
        // NB: An agent can ask again before the first question is answered; each waits its turn and each is answered.
        std::deque<Permission> permissions;
    };
    struct PendingRequest {
        Pending kind;
        std::string key;
        // Which conversation of that key the request is for: one closed and opened again under it is another.
        uint64_t generation { 0 };
    };

    int64_t request(std::string method, Json params, Pending, std::string key = {});
    void notify(std::string method, Json params);
    void respond(Json const& id, Json result);
    void respond_error(Json const& id, int64_t code, std::string message);
    void request_mode(Session&, std::string mode_id, Pending);
    void request_config(Session const&, AcpConfigValue const&);
    void send_changed_config(Session&);
    void send(Json const& message);
    void set_state(State);
    void set_session_state(Session&, SessionState);
    void fail(std::string);

    Session* find(std::string const& key);
    Session const* find(std::string const& key) const;
    Session* find_by_id(std::string const& id);
    void handle_response(PendingRequest const&, Json const& message);
    void handle_session_response(Pending, Session&, Json const& message);
    void session_opened(Session&);
    // Lets one conversation go, telling the pane why; the agent and its other conversations go on.
    void drop_session(Session&, std::string why);
    void handle_update(Json const& params);
    void handle_agent_request(Json const& message);
    // Whether a question is answered yes without the person: a browser tool, or reading or changing files that are all
    // inside the folder.
    bool is_answered_for_the_person(Session const&, Json const& params) const;
    bool is_browser_server(std::string_view name) const;
    void request_session(Session&);
    void request_waiting_sessions();
    void needs_sign_in();
    void answer_all_permissions_with_no(Session&);
    void withdraw_permissions(Session&);

    AcpEvents& m_events;
    std::function<void(std::string)> m_send;
    State m_state { State::NotStarted };
    std::string m_folder;
    Json m_mcp_servers;
    bool m_runs_freely { false };
    bool m_can_load { false };
    bool m_can_close { false };
    bool m_takes_instructions { false };
    std::vector<AcpConfigValue> m_config;
    Json m_claude_settings { Json::object() };
    std::vector<AcpAuthMethod> m_auth_methods;
    int64_t m_next_id { 1 };
    std::map<int64_t, PendingRequest> m_pending;
    std::map<std::string, Session> m_sessions;
    uint64_t m_next_generation { 1 };
};

// A block of Superbird's own words in a message, around `text`, naming the site the person is on. The agent reads it;
// the pane leaves it out of the person's words when a conversation is told again.
std::string superbird_context_block(std::string_view site, std::string_view text);
struct UserWords {
    std::string text;
    // The site of a context block in it, or empty.
    std::string site;
};
// The person's words of a message the agent tells again, without Superbird's blocks, and the site they named.
UserWords user_words_of(std::string_view message);

}
