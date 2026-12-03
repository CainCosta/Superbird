/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <UI/Qt/Superbird/Modules/AI/Core/Json.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// Isolates the AI pane's agents (Claude Code and Codex) from the person's personal instructions, skills and MCP
// servers in ~/.claude, ~/.codex and ~/.agents, while keeping their login, model and provider settings.

// Whether an env entry in the person's ~/.claude/settings.json is a login, model, provider or network setting that the
// AI pane keeps when running Claude Code with settingSources: [].
bool claude_settings_keeps_env_var(std::string_view name);

// Builds the inline Claude Code settings object for the AI pane from the text of the person's ~/.claude/settings.json
// (nothing when absent or unreadable): keeps only login, model and provider settings, and always keeps Remote Control
// and hooks off.
Json claude_settings_for_pane(std::optional<std::string_view> user_settings_json);

// Reads <claude_config_dir>/settings.json (or <home>/.claude/settings.json when claude_config_dir is empty) and
// returns the filtered settings object for the AI pane.
Json load_claude_settings_for_pane(std::string_view home, std::string_view claude_config_dir);

// Filters a Codex config.toml to keep only login, model and provider settings, stripping personal MCP servers,
// instructions, skills, plugins, hooks and project overrides, and appends Superbird's isolation directives
// (project_doc_max_bytes = 0, plugins/apps off, and any host skills in disabled_skill_paths disabled).
std::string filter_codex_config_toml(std::string_view user_toml, std::vector<std::string> const& disabled_skill_paths = {});

// Finds SKILL.md files under <home>/.agents/skills (canonical paths, sorted) so Codex's isolated config can disable
// personal host skills that Codex discovers outside CODEX_HOME.
std::vector<std::string> discover_host_skill_files(std::string_view home);

// Prepares an isolated CODEX_HOME under <ai_folder>/.superbird/codex: links the person's auth.json (when present) and
// writes a filtered config.toml with no personal instructions, skills or MCP servers. Returns the isolated CODEX_HOME
// path, or empty on error.
std::string prepare_isolated_codex_home(std::string_view ai_folder, std::string_view home, std::string_view user_codex_home = {});

}
