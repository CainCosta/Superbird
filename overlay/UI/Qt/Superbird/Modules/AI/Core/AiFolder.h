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

// The AI's own folder: where the agents in the pane work and keep what they make (notes, drafts of themes and scripts,
// what they download), with Superbird's instructions for them at its top. One folder for every agent, so what one
// learns the next can read.

enum class FolderPlatform : uint8_t {
    MacOS,
    // Linux and the other systems that follow the XDG base directory rules.
    Xdg,
};

// Where the folder is when the person has not picked one, by each system's rules for an app's own data:
// ~/Library/Application Support/Superbird/AI on macOS, and $XDG_DATA_HOME/Superbird/AI (by default
// ~/.local/share/Superbird/AI) elsewhere. An XDG_DATA_HOME that is not an absolute path is ignored, as the rules say.
std::string default_ai_folder(FolderPlatform, std::string_view home, std::string_view xdg_data_home);

// The folder to use: the one the person set, with a leading ~ for their home, or the default when they set none, or set
// one that is not an absolute path, the root, their home or a folder that holds it, or a path with . or .. in it.
std::string resolve_ai_folder(std::string_view chosen, std::string_view home, std::string const& default_folder);

// The Superbird-owned instruction file installed in the AI folder, which both Claude Code and Codex read when they
// start a conversation in the pane.
std::string_view instruction_file_name();

// Earlier per-agent instruction files Superbird wrote before consolidating onto SUPERBIRD.md. Only removed when they
// still carry Superbird's managed marker; any file the person wrote or customized is left alone.
std::vector<std::string_view> const& legacy_instruction_file_names();

// Superbird's instructions for an agent in its folder (the pane's soul + live tool map), written to SUPERBIRD.md.
std::string const& agent_instructions();

// Reads the instructions from <folder>/SUPERBIRD.md when present as a regular file inside `folder`, falling back to
// agent_instructions() otherwise.
std::string read_ai_folder_instructions(std::string_view folder);

// Joins the AI folder instructions and the per-site conversation instructions for ACP session/new and session/load.
std::string combine_session_instructions(std::string_view folder_instructions, std::string_view site_instructions);

// Whether a file is one Superbird wrote and keeps up to date: it still starts with Superbird's first line.
bool is_written_by_superbird(std::string_view text);

// Whether to write the instructions over a file that holds `existing` (nothing when there is no file): a file Superbird
// wrote is kept up to date while it still starts with Superbird's first line, and one the person wrote, or whose first
// line they removed, is theirs and left alone.
bool should_write_instructions(std::optional<std::string> const& existing);

}
