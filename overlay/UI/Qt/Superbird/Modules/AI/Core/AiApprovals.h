/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// An app the person allowed to use their tabs. Its id is what Superbird could tell of the program that started
// superbird-mcp (the path of its executable), so another program with the same name does not inherit the approval.
struct ApprovedApp {
    std::string id;
    std::string name;
    int64_t approved_at { 0 };
    int64_t last_used_at { 0 };

    bool operator==(ApprovedApp const&) const = default;
};

// The app that started superbird-mcp, as far as Superbird can tell.
struct AppIdentity {
    std::string id;
    std::string name;
};

// Names the app from the executables of the processes that started superbird-mcp, nearest first. An app that is a
// macOS bundle ("Claude.app") is the outermost bundle on the way up, so the helpers it starts approve as the app;
// anything else is the nearest process itself. Nothing when the list is empty.
std::optional<AppIdentity> identify_app(std::vector<std::string> const& executable_paths);

// The apps the person approved, remembered until they remove them. Kept as a file in the profile.
class ApprovedApps {
public:
    bool is_approved(std::string_view id) const;
    void approve(std::string id, std::string name, int64_t now);
    bool remove(std::string_view id);
    // Returns whether the use changed what is kept, so the caller can save.
    bool note_use(std::string_view id, int64_t now);
    std::vector<ApprovedApp> const& apps() const { return m_apps; }

    std::string to_json() const;
    // The apps in a saved file; whatever in it is not understood is dropped. An unreadable file approves nothing.
    static ApprovedApps from_json(std::string_view);

private:
    std::vector<ApprovedApp> m_apps;
};

}
