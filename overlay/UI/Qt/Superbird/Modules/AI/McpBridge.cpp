/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiPolicy.h>
#include <UI/Qt/Superbird/Modules/AI/Core/McpSession.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Wire.h>
#include <UI/Qt/Superbird/Modules/AI/McpBridge.h>

#include <cerrno>
#include <cstring>
#include <map>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace Superbird::Ai {

namespace {

// Where a tool call goes: the browser, over a socket the bridge opens when it needs one and again after the browser
// closes it.
class BrowserBackend final : public McpBackend {
public:
    ~BrowserBackend() override { disconnect(); }

    int socket_fd() const { return m_fd; }
    bool has_pending_calls() const { return !m_pending.empty(); }

    void call_tool(std::string_view name, Json const& arguments, std::function<void(ToolResult)> done) override
    {
        if (m_fd < 0 && !connect_to_browser()) {
            done(ToolResult::error(std::string(AI_IS_OFF)));
            return;
        }
        auto id = m_next_id++;
        auto line = serialize_wire_request({ id, std::string(name), arguments }) + "\n";
        if (!write_all(line)) {
            disconnect();
            done(ToolResult::error(std::string(AI_IS_OFF)));
            return;
        }
        m_pending.emplace(id, std::move(done));
    }

    void read_from_browser()
    {
        char buffer[65536];
        auto count = ::read(m_fd, buffer, sizeof(buffer));
        if (count < 0 && errno == EINTR)
            return;
        if (count <= 0) {
            disconnect();
            return;
        }
        m_incoming.append(buffer, static_cast<size_t>(count));
        size_t newline;
        while ((newline = m_incoming.find('\n')) != std::string::npos) {
            auto line = m_incoming.substr(0, newline);
            m_incoming.erase(0, newline + 1);
            auto response = parse_wire_response(line);
            if (!response)
                continue;
            auto it = m_pending.find(response->id);
            if (it == m_pending.end())
                continue;
            auto done = std::move(it->second);
            m_pending.erase(it);
            done(std::move(response->result));
        }
    }

private:
    bool connect_to_browser()
    {
        auto path = socket_path();
        sockaddr_un address {};
        address.sun_family = AF_UNIX;
        if (path.size() >= sizeof(address.sun_path))
            return false;
        std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
        int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0)
            return false;
        if (::connect(fd, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0) {
            ::close(fd);
            return false;
        }
#if defined(__APPLE__)
        int no_sigpipe = 1;
        ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &no_sigpipe, sizeof(no_sigpipe));
#endif
        m_fd = fd;
        return true;
    }

    bool write_all(std::string const& data)
    {
        size_t written = 0;
        while (written < data.size()) {
            auto count = ::write(m_fd, data.data() + written, data.size() - written);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                return false;
            written += static_cast<size_t>(count);
        }
        return true;
    }

    void disconnect()
    {
        if (m_fd >= 0)
            ::close(m_fd);
        m_fd = -1;
        m_incoming.clear();
        // NB: A call the browser never answered is told so, so the app does not wait for it forever. Stop is not this: the
        //     browser answers each call it ends and keeps the connection.
        auto pending = std::move(m_pending);
        m_pending.clear();
        for (auto& [id, done] : pending)
            done(ToolResult::error(std::string(AI_IS_OFF)));
    }

    int m_fd { -1 };
    int64_t m_next_id { 1 };
    std::string m_incoming;
    std::map<int64_t, std::function<void(ToolResult)>> m_pending;
};

}

int run_mcp_bridge()
{
    BrowserBackend backend;
    McpSession session(backend);
    std::string input;
    bool input_open = true;

    auto send = [](std::string message) {
        message += '\n';
        size_t written = 0;
        while (written < message.size()) {
            auto count = ::write(STDOUT_FILENO, message.data() + written, message.size() - written);
            if (count < 0 && errno == EINTR)
                continue;
            if (count <= 0)
                return;
            written += static_cast<size_t>(count);
        }
    };

    // The app closing the bridge's input ends it once the calls it made are answered.
    while (input_open || backend.has_pending_calls()) {
        pollfd fds[2];
        nfds_t count = 0;
        if (input_open)
            fds[count++] = { STDIN_FILENO, POLLIN, 0 };
        auto browser_index = count;
        if (backend.socket_fd() >= 0)
            fds[count++] = { backend.socket_fd(), POLLIN, 0 };
        if (count == 0)
            break;
        if (::poll(fds, count, -1) < 0) {
            if (errno == EINTR)
                continue;
            return 1;
        }
        if (input_open && (fds[0].revents & (POLLIN | POLLHUP))) {
            char buffer[65536];
            auto bytes = ::read(STDIN_FILENO, buffer, sizeof(buffer));
            if (bytes <= 0) {
                input_open = false;
            } else {
                input.append(buffer, static_cast<size_t>(bytes));
                size_t newline;
                while ((newline = input.find('\n')) != std::string::npos) {
                    auto line = input.substr(0, newline);
                    input.erase(0, newline + 1);
                    if (!line.empty())
                        session.handle_message(line, send);
                }
            }
        }
        if (browser_index < count && (fds[browser_index].revents & (POLLIN | POLLHUP | POLLERR)))
            backend.read_from_browser();
    }
    return 0;
}

}
