/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AiApprovals.h>
#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

namespace Superbird::Ai {

bool ApprovedApps::is_approved(std::string_view id) const
{
    for (auto const& app : m_apps) {
        if (app.id == id)
            return true;
    }
    return false;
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
    for (auto it = m_apps.begin(); it != m_apps.end(); ++it) {
        if (it->id == id) {
            m_apps.erase(it);
            return true;
        }
    }
    return false;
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

std::optional<AppIdentity> identify_app(std::vector<std::string> const& executable_paths)
{
    if (executable_paths.empty())
        return std::nullopt;
    auto base_name = [](std::string_view path) {
        auto slash = path.rfind('/');
        return std::string(slash == std::string_view::npos ? path : path.substr(slash + 1));
    };
    for (auto const& path : executable_paths) {
        auto bundle_end = path.find(".app/");
        if (bundle_end == std::string::npos)
            continue;
        auto bundle = path.substr(0, bundle_end + 4);
        auto name = base_name(bundle);
        name.resize(name.size() - 4);
        return AppIdentity { bundle, name };
    }
    auto const& nearest = executable_paths.front();
    return AppIdentity { nearest, base_name(nearest) };
}

}
