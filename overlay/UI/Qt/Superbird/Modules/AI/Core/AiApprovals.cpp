/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <algorithm>

namespace Superbird::Ai {

bool ApprovedApps::is_approved(std::string_view id) const
{
    return std::any_of(m_apps.begin(), m_apps.end(), [&](auto const& app) { return app.id == id; });
}

void ApprovedApps::approve(std::string id, std::string name, int64_t now)
{
    for (auto& app : m_apps) {
        if (app.id == id) {
            app.name = std::move(name);
            app.last_used_at = now;
            return;
        }
    }
    m_apps.push_back({ std::move(id), std::move(name), now, now });
}

bool ApprovedApps::remove(std::string_view id)
{
    auto it = std::find_if(m_apps.begin(), m_apps.end(), [&](auto const& app) { return app.id == id; });
    if (it == m_apps.end())
        return false;
    m_apps.erase(it);
    return true;
}

bool ApprovedApps::note_use(std::string_view id, int64_t now)
{
    for (auto& app : m_apps) {
        if (app.id == id) {
            // NB: The time is kept to the minute, so a burst of calls saves the file once, not once per call.
            if (now / 60 == app.last_used_at / 60)
                return false;
            app.last_used_at = now;
            return true;
        }
    }
    return false;
}

std::string ApprovedApps::to_json() const
{
    auto apps = Json::array();
    for (auto const& app : m_apps) {
        auto entry = Json::object();
        entry.set("id", Json::string(app.id));
        entry.set("name", Json::string(app.name));
        entry.set("approved_at", Json::integer(app.approved_at));
        entry.set("last_used_at", Json::integer(app.last_used_at));
        apps.append(std::move(entry));
    }
    auto root = Json::object();
    root.set("version", Json::integer(1));
    root.set("apps", std::move(apps));
    return root.serialize();
}

ApprovedApps ApprovedApps::from_json(std::string_view text)
{
    ApprovedApps result;
    auto root = Json::parse(text);
    if (!root)
        return result;
    auto const* apps = root->find("apps");
    if (!apps || !apps->is_array())
        return result;
    for (auto const& entry : apps->items()) {
        auto id = entry.string_at("id");
        auto name = entry.string_at("name");
        if (!id || id->empty() || !name)
            continue;
        result.m_apps.push_back({ *id, *name, entry.integer_at("approved_at").value_or(0), entry.integer_at("last_used_at").value_or(0) });
    }
    return result;
}

static std::string base_name(std::string_view path)
{
    while (path.size() > 1 && path.back() == '/')
        path.remove_suffix(1);
    auto slash = path.rfind('/');
    return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
}

static bool is_shell(std::string_view name)
{
    for (std::string_view shell : { "sh", "bash", "zsh", "dash", "ksh", "fish", "tcsh", "csh" }) {
        if (name == shell)
            return true;
    }
    return false;
}

// A program that only starts another one, so the app is further up.
static bool is_wrapper(std::string_view name)
{
    return is_shell(name) || name == "env" || name == "login" || name == "nohup";
}

// A program that runs the script it is given, so the script is the app.
static bool is_interpreter(std::string_view name)
{
    for (std::string_view interpreter : { "node", "nodejs", "bun", "deno", "ruby", "perl", "php" }) {
        if (name == interpreter)
            return true;
    }
    return name.starts_with("python");
}

// The outermost macOS bundle a path is in ("/Applications/Claude.app"), or nothing.
static std::optional<std::string> bundle_of(std::string_view path)
{
    auto end = path.find(".app/");
    if (end == std::string_view::npos)
        return std::nullopt;
    return std::string(path.substr(0, end + 4));
}

static std::string bundle_name(std::string_view bundle)
{
    auto name = base_name(bundle);
    return name.size() > 4 ? name.substr(0, name.size() - 4) : name;
}

// The script an interpreter or shell runs, made absolute, or nothing (for code given inline, or none).
static std::optional<std::string> script_of(LaunchingProcess const& process)
{
    for (size_t index = 1; index < process.arguments.size(); ++index) {
        auto const& argument = process.arguments[index];
        // NB: Code given inline is no script; and an option's value (a module to preload, a path to search) is not
        //     the script, or one script could name another to take its approval.
        for (std::string_view inline_code : { "-c", "-e", "-p", "--eval", "--print" }) {
            if (argument == inline_code)
                return std::nullopt;
        }
        if (argument == "-m" && index + 1 < process.arguments.size())
            return "-m " + process.arguments[index + 1];
        bool takes_value = false;
        for (std::string_view option : { "-r", "--require", "--import", "--loader", "--experimental-loader", "-I", "-W", "-X", "--config", "--env-file" }) {
            if (argument == option)
                takes_value = true;
        }
        if (takes_value) {
            ++index;
            continue;
        }
        if (argument.empty() || argument.front() == '-' || argument == "run")
            continue;
        if (argument.front() == '/' || process.working_directory.empty())
            return argument;
        return process.working_directory + (process.working_directory.back() == '/' ? "" : "/") + argument;
    }
    return std::nullopt;
}

// A short name for a script: its package when it is one ("@scope/tool" from ".../node_modules/@scope/tool/dist/cli.js"),
// otherwise its file name.
static std::string script_name(std::string_view script)
{
    static constexpr std::string_view MODULES = "node_modules/";
    auto at = script.rfind(MODULES);
    if (at != std::string_view::npos) {
        auto rest = script.substr(at + MODULES.size());
        auto end = rest.find('/');
        if (!rest.empty() && rest.front() == '@' && end != std::string_view::npos)
            end = rest.find('/', end + 1);
        auto package = rest.substr(0, end);
        if (!package.empty())
            return std::string(package);
    }
    return base_name(script);
}

std::optional<AppIdentity> identify_app(std::vector<LaunchingProcess> const& processes)
{
    if (processes.empty())
        return std::nullopt;
    size_t nearest = 0;
    // NB: A shell running a script file is that script; one running a command (-c) or a session is passed over.
    while (nearest + 1 < processes.size()) {
        auto name = base_name(processes[nearest].executable);
        if (!is_wrapper(name) || (is_shell(name) && script_of(processes[nearest])))
            break;
        ++nearest;
    }
    auto const& process = processes[nearest];
    auto name = base_name(process.executable);

    AppIdentity identity;
    std::optional<std::string> own_bundle = bundle_of(process.executable);
    if (own_bundle) {
        identity = { *own_bundle, bundle_name(*own_bundle) };
    } else if (auto script = (is_interpreter(name) || is_shell(name)) ? script_of(process) : std::nullopt) {
        identity = { process.executable + " " + *script, script_name(*script) };
    } else {
        identity = { process.executable, name };
    }

    // The app it runs under, so the person can tell a script started from a terminal from one an app started.
    for (size_t index = nearest + 1; index < processes.size(); ++index) {
        auto bundle = bundle_of(processes[index].executable);
        if (!bundle || bundle == own_bundle)
            continue;
        identity.name += " (from " + bundle_name(*bundle) + ")";
        break;
    }
    return identity;
}

}
