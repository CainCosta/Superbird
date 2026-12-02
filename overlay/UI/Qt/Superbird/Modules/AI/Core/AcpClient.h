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

// The MCP server of a Claude Code tool name, mcp__<server>__<tool>; nothing for any other name.
std::optional<std::string> mcp_server_of_tool_name(std::string_view);

// Whether `path` (absolute, or relative to `folder`) is in `folder` or one of its folders, once symbolic links and .. are
// followed, so neither can lead out of it. A file that does not exist yet is judged by the folders it would be in.
bool path_is_inside_folder(std::string_view path, std::string_view folder);

// Whether `path`, in `folder`, is one an agent's setup comes from: AGENTS.md or CLAUDE.md at the top of the folder, or
// anything under a name that starts with a dot (.claude, .codex, .mcp.json, .git). True when it cannot be told.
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

class AcpEvents {
public:
    virtual ~AcpEvents() = default;
    virtual void on_state_changed() = 0;
    // The agent needs the person to pick how to sign in; each method is something the agent itself offers. The list
    // is empty when the agent offers none, and the person signs in outside Superbird and tries again.
    virtual void on_sign_in_needed(std::vector<AcpAuthMethod> const&) = 0;
    virtual void on_agent_text(std::string const&) = 0;
    virtual void on_agent_thought(std::string const&) = 0;
    virtual void on_tool(std::string const& id, std::string const& title, std::string const& status) = 0;
    virtual void on_permission_request(AcpPermissionRequest const&) = 0;
    // No request is waiting any more, because the agent ended the turn or the person stopped it.
    virtual void on_permission_withdrawn() = 0;
    virtual void on_turn_ended(std::string const& stop_reason) = 0;
    virtual void on_problem(std::string const&) = 0;
};

// One conversation with one agent: the Agent Client Protocol over JSON-RPC, a line at a time. It knows nothing of
// processes or windows; the pane starts the adapter, feeds this its lines and shows what it reports.
class AcpClient {
public:
    enum class State : uint8_t {
        NotStarted,
        Starting,
        NeedsSignIn,
        Ready,
        Working,
        Failed,
    };

    AcpClient(AcpEvents&, std::function<void(std::string)> send_line);

    State state() const { return m_state; }

    // Whether the agent runs commands without asking. Off by default: the session is kept in the agent's mode that asks
    // first, and its questions go to the person, except those about the browser (the MCP servers given to start()) and
    // about reading or changing files inside the folder given to start(), which are answered yes for that once. On:
    // every question is answered yes at once, and the pane only shows what the agent did. Set before start().
    void set_runs_freely(bool runs_freely) { m_runs_freely = runs_freely; }
    bool runs_freely() const { return m_runs_freely; }

    // The model and effort the session starts with, in order (the model first, as it decides which efforts there are).
    // An option left out keeps the agent's own default. An agent that does not offer a value goes on with its own.
    void set_config_values(std::vector<AcpConfigValue> values) { m_config = std::move(values); }
    std::vector<AcpConfigValue> const& config_values() const { return m_config; }
    // Changes the values while the session runs: each one that changed is sent to the agent. Before the session is
    // made, they are what it starts with.
    void update_config_values(std::vector<AcpConfigValue>);

    // Starts the conversation: the agent works in `folder` and reaches the browser through the MCP servers listed.
    void start(std::string folder, Json mcp_servers);
    void receive_line(std::string_view);
    // `api_key`, when not empty, goes to the agent with a sign-in that takes one.
    void sign_in(std::string method_id, std::string api_key = {});
    // After the person signed in outside Superbird (in a terminal), starts the session again.
    void retry_after_sign_in();
    void send_prompt(std::string text);
    // Ends the turn, and answers a waiting question with no.
    void stop();
    // `option_id` is one of the options of the request shown, the oldest waiting. The next one is shown after it.
    void answer_permission(std::string const& option_id);
    // The adapter process ended.
    void process_ended(std::string const& why);

    bool is_asking() const { return !m_permissions.empty(); }

private:
    enum class Pending : uint8_t { Initialize, NewSession, SignIn, SetMode, ModeBack, SetConfig, Prompt };

    int64_t request(std::string method, Json params, Pending);
    void notify(std::string method, Json params);
    void respond(Json const& id, Json result);
    void respond_error(Json const& id, int64_t code, std::string message);
    void request_mode(std::string mode_id, Pending);
    void request_config(AcpConfigValue const&);
    void send_changed_config();
    void send(Json const& message);
    void set_state(State);
    void fail(std::string);

    void handle_response(Pending, Json const& message);
    void handle_update(Json const& params);
    void handle_agent_request(Json const& message);
    // Whether a question is answered yes without the person: a browser tool, or reading or changing files that are all
    // inside the folder.
    bool is_answered_for_the_person(Json const& params) const;
    bool is_browser_server(std::string_view name) const;
    void create_session();
    void answer_all_permissions_with_no();
    void withdraw_permissions();

    AcpEvents& m_events;
    std::function<void(std::string)> m_send;
    State m_state { State::NotStarted };
    std::string m_folder;
    Json m_mcp_servers;
    std::string m_session_id;
    // The mode that asks first, which the session is kept in unless the agent runs freely.
    std::string m_safe_mode;
    bool m_runs_freely { false };
    std::vector<AcpConfigValue> m_config;
    // The values the agent was last given, with session/new or session/set_config_option.
    std::vector<AcpConfigValue> m_sent_config;
    // The MCP server each tool call of the turn uses, by its id, for a question that names only the call.
    std::map<std::string, std::string> m_tool_servers;
    std::vector<AcpAuthMethod> m_auth_methods;
    int64_t m_next_id { 1 };
    std::map<int64_t, Pending> m_pending;

    struct Permission {
        Json id;
        AcpPermissionRequest shown;
    };
    // NB: An agent can ask again before the first question is answered; each waits its turn and each is answered.
    std::deque<Permission> m_permissions;
};

}
