/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/ProcessIdentity.h>

#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

#if defined(__APPLE__)
#    include <libproc.h>
#    include <sys/un.h>
#else
#    include <cstdio>
#    include <cstring>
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

std::vector<std::string> launching_executables(int connected_socket)
{
    std::vector<std::string> executables;
    auto pid = peer_of(connected_socket);
    if (pid <= 0)
        return executables;
    pid = parent_of(pid);
    for (int depth = 0; depth < MAX_ANCESTORS && pid > 1; ++depth) {
        if (auto path = executable_of(pid); !path.empty())
            executables.push_back(std::move(path));
        pid = parent_of(pid);
    }
    return executables;
}

}
