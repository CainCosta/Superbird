/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <cstdint>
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
};

std::vector<AcpAgent> const& acp_agents();
AcpAgent const* find_acp_agent(std::string_view id);
// The program and arguments that start the adapter, to be run through the person's shell so that a Node.js from
// Homebrew or nvm is found.
std::vector<std::string> acp_launch_arguments(AcpAgent const&);

// The folder each agent works in, as the person chose it. Kept as a file in the profile; an agent without a folder does
// not start.
class AgentFolders {
public:
    std::optional<std::string> folder_for(std::string_view agent_id) const;
    void set_folder(std::string agent_id, std::string folder);

    std::string to_json() const;
    // The folders in a saved file; whatever in it is not understood is dropped.
    static AgentFolders from_json(std::string_view);

private:
    std::map<std::string, std::string> m_folders;
};

struct AcpAuthMethod {
    std::string id;
    std::string name;
    std::string description;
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
    std::string detail;
    // Only the choices for this one command: the pane never offers "always", so every command asks first.
    std::vector<AcpPermissionOption> options;
};

class AcpEvents {
public:
    virtual ~AcpEvents() = default;
    virtual void on_state_changed() = 0;
    // The agent needs the person to pick how to sign in; each method is something the agent itself offers.
    virtual void on_sign_in_needed(std::vector<AcpAuthMethod> const&) = 0;
    virtual void on_agent_text(std::string const&) = 0;
    virtual void on_agent_thought(std::string const&) = 0;
    virtual void on_tool(std::string const& id, std::string const& title, std::string const& status) = 0;
    virtual void on_permission_request(AcpPermissionRequest const&) = 0;
    // The request is no longer waiting, because the agent ended the turn or the person stopped it.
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

    // Starts the conversation: the agent works in `folder` and reaches the browser through the MCP servers listed.
    void start(std::string folder, Json mcp_servers);
    void receive_line(std::string_view);
    void sign_in(std::string method_id);
    void send_prompt(std::string text);
    // Ends the turn, and answers a waiting question with no.
    void stop();
    // `option_id` is one of the waiting request's options.
    void answer_permission(std::string const& option_id);
    // The adapter process ended.
    void process_ended(std::string const& why);

    bool is_asking() const { return m_permission.has_value(); }

private:
    enum class Pending : uint8_t { Initialize, NewSession, SignIn, SetMode, Prompt };

    int64_t request(std::string method, Json params, Pending);
    void notify(std::string method, Json params);
    void respond(Json const& id, Json result);
    void respond_error(Json const& id, int64_t code, std::string message);
    void send(Json const& message);
    void set_state(State);
    void fail(std::string);

    void handle_response(Pending, Json const& message);
    void handle_update(Json const& params);
    void handle_agent_request(Json const& message);
    void create_session();

    AcpEvents& m_events;
    std::function<void(std::string)> m_send;
    State m_state { State::NotStarted };
    std::string m_folder;
    Json m_mcp_servers;
    std::string m_session_id;
    std::vector<AcpAuthMethod> m_auth_methods;
    int64_t m_next_id { 1 };
    std::map<int64_t, Pending> m_pending;

    struct Permission {
        Json id;
        std::vector<AcpPermissionOption> options;
    };
    std::optional<Permission> m_permission;
};

}
