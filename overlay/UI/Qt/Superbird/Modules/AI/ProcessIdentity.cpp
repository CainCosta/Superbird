/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/ProcessIdentity.h>

#include <climits>
#include <cstdlib>
#include <cstring>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
#    include <libproc.h>
#    include <sys/sysctl.h>
#    include <sys/un.h>
#else
#    include <cstdio>
#    include <fstream>
#    include <sstream>
#endif

namespace Superbird::Ai {

// How far up to look for an app: past a shell, a package runner and a helper or two, and no further.
static constexpr int MAX_ANCESTORS = 12;

#if defined(__APPLE__)

static pid_t parent_of(pid_t pid)
{
    proc_bsdinfo info {};
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &info, sizeof(info)) != static_cast<int>(sizeof(info)))
        return 0;
    return static_cast<pid_t>(info.pbi_ppid);
}

static std::string executable_of(pid_t pid)
{
    char path[PROC_PIDPATHINFO_MAXSIZE];
    auto length = proc_pidpath(pid, path, sizeof(path));
    return length > 0 ? std::string(path, static_cast<size_t>(length)) : std::string();
}

static std::vector<std::string> arguments_of(pid_t pid)
{
    std::vector<std::string> arguments;
    int maximum = 0;
    size_t size = sizeof(maximum);
    int argmax_name[] = { CTL_KERN, KERN_ARGMAX };
    if (sysctl(argmax_name, 2, &maximum, &size, nullptr, 0) != 0 || maximum <= 0)
        return arguments;
    std::string buffer(static_cast<size_t>(maximum), '\0');
    size = buffer.size();
    int name[] = { CTL_KERN, KERN_PROCARGS2, pid };
    if (sysctl(name, 3, buffer.data(), &size, nullptr, 0) != 0 || size < sizeof(int))
        return arguments;
    // The count of arguments, the executable's path, padding, then the arguments one after another.
    int count = 0;
    std::memcpy(&count, buffer.data(), sizeof(count));
    size_t at = sizeof(count);
    while (at < size && buffer[at] != '\0')
        ++at;
    while (at < size && buffer[at] == '\0')
        ++at;
    while (at < size && static_cast<int>(arguments.size()) < count) {
        auto end = buffer.find('\0', at);
        if (end == std::string::npos || end > size)
            end = size;
        arguments.emplace_back(buffer.data() + at, end - at);
        at = end + 1;
    }
    return arguments;
}

static std::string working_directory_of(pid_t pid)
{
    proc_vnodepathinfo info {};
    if (proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &info, sizeof(info)) != static_cast<int>(sizeof(info)))
        return {};
    return info.pvi_cdir.vip_path;
}

static pid_t peer_of(int socket)
{
    pid_t pid = 0;
    socklen_t size = sizeof(pid);
    if (getsockopt(socket, SOL_LOCAL, LOCAL_PEERPID, &pid, &size) != 0)
        return 0;
    return pid;
}

#else

static pid_t parent_of(pid_t pid)
{
    std::ifstream stat("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(stat, line))
        return 0;
    // The name is in parentheses and may hold spaces and parentheses itself, so read on from the last one.
    auto end = line.rfind(')');
    if (end == std::string::npos)
        return 0;
    std::istringstream rest(line.substr(end + 1));
    std::string state;
    long parent = 0;
    rest >> state >> parent;
    return static_cast<pid_t>(parent);
}

static std::string executable_of(pid_t pid)
{
    char path[4096];
    auto length = readlink(("/proc/" + std::to_string(pid) + "/exe").c_str(), path, sizeof(path));
    std::string result = length > 0 ? std::string(path, static_cast<size_t>(length)) : std::string();
    // NB: A program replaced on disk while it runs (an update) reads as "<path> (deleted)".
    static constexpr std::string_view DELETED = " (deleted)";
    if (result.ends_with(DELETED))
        result.resize(result.size() - DELETED.size());
    return result;
}

static std::vector<std::string> arguments_of(pid_t pid)
{
    std::vector<std::string> arguments;
    std::ifstream file("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    std::string argument;
    while (std::getline(file, argument, '\0'))
        arguments.push_back(argument);
    return arguments;
}

static std::string working_directory_of(pid_t pid)
{
    char path[4096];
    auto length = readlink(("/proc/" + std::to_string(pid) + "/cwd").c_str(), path, sizeof(path));
    return length > 0 ? std::string(path, static_cast<size_t>(length)) : std::string();
}

static pid_t peer_of(int socket)
{
    ucred credentials {};
    socklen_t size = sizeof(credentials);
    if (getsockopt(socket, SOL_SOCKET, SO_PEERCRED, &credentials, &size) != 0)
        return 0;
    return credentials.pid;
}

#endif

static std::string real_path(std::string const& path)
{
    char resolved[PATH_MAX];
    if (path.empty() || !realpath(path.c_str(), resolved))
        return path;
    return resolved;
}

std::optional<std::vector<LaunchingProcess>> launching_processes(int connected_socket)
{
    auto pid = peer_of(connected_socket);
    if (pid <= 0)
        return std::nullopt;
    // Only superbird-mcp speaks to the browser, so whatever else connects has no say in who the app is.
    auto peer = real_path(executable_of(pid));
    if (peer.empty() || peer != real_path(executable_of(getpid())))
        return std::nullopt;
    std::vector<LaunchingProcess> processes;
    pid = parent_of(pid);
    for (int depth = 0; depth < MAX_ANCESTORS && pid > 1; ++depth) {
        if (auto path = executable_of(pid); !path.empty())
            processes.push_back({ std::move(path), arguments_of(pid), working_directory_of(pid) });
        pid = parent_of(pid);
    }
    if (processes.empty())
        return std::nullopt;
    return processes;
}

std::vector<int64_t> peer_lineage(int connected_socket)
{
    std::vector<int64_t> lineage;
    auto pid = peer_of(connected_socket);
    if (pid <= 0)
        return lineage;
    if (auto group = getpgid(pid); group > 0)
        lineage.push_back(group);
    pid = parent_of(pid);
    for (int depth = 0; depth < MAX_ANCESTORS && pid > 1; ++depth) {
        lineage.push_back(pid);
        pid = parent_of(pid);
    }
    return lineage;
}

}
