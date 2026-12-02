/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace Superbird::Ai {

// An Agent Skill that ships in Superbird: the text of its SKILL.md. The files in Skills/ are the source and Skills.cpp
// holds the same text, since the browser carries no resource files for this; a unit test keeps the two equal.
struct Skill {
    std::string_view name;
    std::string_view description;
    std::string_view markdown;
};

std::vector<Skill> const& skills();
Skill const* find_skill(std::string_view name);

// What the connection tells an AI about the site tools and skills: in its instructions, and as the "overview" of
// site_guide.
std::string_view site_overview();

// How an AI tells work in the tab the person is looking at from an errand it does in the AI workspace, for the
// connection's instructions and the AI folder's AGENTS.md and CLAUDE.md. Markdown.
std::string_view where_to_work_guide();

// The words site_guide answers with for a topic ("overview", or a skill's name with dashes or underscores), or nothing
// for a topic that does not exist.
std::string site_guide_text(std::string_view topic);

}
