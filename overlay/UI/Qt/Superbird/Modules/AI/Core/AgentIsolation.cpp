/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 */

#include <UI/Qt/Superbird/Modules/AI/Core/AgentIsolation.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <set>
#include <system_error>
#include <unistd.h>

namespace Superbird::Ai {

namespace {

constexpr std::streamsize MAX_CONFIG_BYTES = 1024 * 1024;
constexpr size_t MAX_HOST_SKILLS = 256;
constexpr int MAX_HOST_SKILL_DEPTH = 4;

std::optional<std::string> read_small_file(std::filesystem::path const& path)
{
    std::ifstream file(path, std::ios::binary);
    if (!file)
        return std::nullopt;
    std::string text(static_cast<size_t>(MAX_CONFIG_BYTES) + 1, '\0');
    file.read(text.data(), MAX_CONFIG_BYTES + 1);
    auto count = file.gcount();
    if (count < 0 || count > MAX_CONFIG_BYTES)
        return std::nullopt;
    text.resize(static_cast<size_t>(count));
    return text;
}

std::string_view trim_ascii(std::string_view text)
{
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t' || text.front() == '\r' || text.front() == '\n'))
        text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t' || text.back() == '\r' || text.back() == '\n'))
        text.remove_suffix(1);
    return text;
}

std::string toml_basic_string(std::string_view text)
{
    std::string out;
    out.reserve(text.size() + 2);
    out += '"';
    for (unsigned char c : text) {
        if (c == '\\')
            out += "\\\\";
        else if (c == '"')
            out += "\\\"";
        else if (c == '\n')
            out += "\\n";
        else if (c == '\r')
            out += "\\r";
        else if (c == '\t')
            out += "\\t";
        else if (c < 0x20 || c == 0x7f) {
            char buf[8];
            std::snprintf(buf, sizeof(buf), "\\u%04x", static_cast<unsigned>(c));
            out += buf;
        } else {
            out += static_cast<char>(c);
        }
    }
    out += '"';
    return out;
}

// Safe Codex top-level (and profile) keys: login, model, reasoning and provider selection only.
bool is_safe_codex_key(std::string_view key)
{
    static constexpr std::array<std::string_view, 17> safe_keys {
        "model",
        "model_provider",
        "model_reasoning_effort",
        "model_reasoning_summary",
        "model_verbosity",
        "model_context_window",
        "model_auto_compact_token_limit",
        "model_auto_compact_token_limit_scope",
        "service_tier",
        "profile",
        "cli_auth_credentials_store",
        "chatgpt_base_url",
        "forced_chatgpt_workspace_id",
        "forced_login_method",
        "openai_base_url",
        "oss_provider",
        "review_model",
    };
    return std::find(safe_keys.begin(), safe_keys.end(), key) != safe_keys.end();
}

// Splits a TOML dotted key or table path (e.g. `model_providers."my-gw".http_headers`) into unquoted segments.
std::vector<std::string> parse_toml_key_path(std::string_view raw)
{
    std::vector<std::string> segments;
    size_t i = 0;
    auto skip_ws = [&] {
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == '\t'))
            ++i;
    };
    while (i < raw.size()) {
        skip_ws();
        if (i >= raw.size())
            break;
        std::string segment;
        if (raw[i] == '"') {
            ++i;
            while (i < raw.size() && raw[i] != '"') {
                if (raw[i] == '\\' && i + 1 < raw.size()) {
                    ++i;
                    segment += raw[i++];
                } else {
                    segment += raw[i++];
                }
            }
            if (i >= raw.size())
                return {};
            ++i;
        } else if (raw[i] == '\'') {
            ++i;
            while (i < raw.size() && raw[i] != '\'')
                segment += raw[i++];
            if (i >= raw.size())
                return {};
            ++i;
        } else {
            size_t start = i;
            while (i < raw.size() && raw[i] != '.' && raw[i] != ' ' && raw[i] != '\t')
                ++i;
            segment = std::string(raw.substr(start, i - start));
            if (segment.empty())
                return {};
        }
        segments.push_back(std::move(segment));
        skip_ws();
        if (i < raw.size()) {
            if (raw[i] != '.')
                return {};
            ++i;
        }
    }
    return segments;
}

// Finds the '=' separating key from value in a TOML assignment line, ignoring '=' inside quoted keys.
size_t find_toml_equals(std::string_view line)
{
    bool in_double = false;
    bool in_single = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (in_double) {
            if (c == '\\' && i + 1 < line.size())
                ++i;
            else if (c == '"')
                in_double = false;
        } else if (in_single) {
            if (c == '\'')
                in_single = false;
        } else {
            if (c == '"')
                in_double = true;
            else if (c == '\'')
                in_single = true;
            else if (c == '#')
                return std::string_view::npos;
            else if (c == '=')
                return i;
        }
    }
    return std::string_view::npos;
}

// Tracks whether a TOML value continues onto the next line (open multiline string or unbalanced [] / {}).
struct TomlValueState {
    bool in_ml_double { false };
    bool in_ml_single { false };
    int bracket_depth { 0 };
    int brace_depth { 0 };

    bool is_open() const { return in_ml_double || in_ml_single || bracket_depth > 0 || brace_depth > 0; }

    void feed(std::string_view text)
    {
        bool in_double = false;
        bool in_single = false;
        for (size_t i = 0; i < text.size(); ++i) {
            if (in_ml_double) {
                if (text[i] == '\\' && i + 1 < text.size()) {
                    ++i;
                    continue;
                }
                if (i + 2 < text.size() && text[i] == '"' && text[i + 1] == '"' && text[i + 2] == '"') {
                    // TOML allows one or two extra quotes immediately before the closing delimiter.
                    while (i + 3 < text.size() && text[i + 3] == '"')
                        ++i;
                    in_ml_double = false;
                    i += 2;
                }
                continue;
            }
            if (in_ml_single) {
                if (i + 2 < text.size() && text[i] == '\'' && text[i + 1] == '\'' && text[i + 2] == '\'') {
                    while (i + 3 < text.size() && text[i + 3] == '\'')
                        ++i;
                    in_ml_single = false;
                    i += 2;
                }
                continue;
            }
            if (in_double) {
                if (text[i] == '\\' && i + 1 < text.size())
                    ++i;
                else if (text[i] == '"')
                    in_double = false;
                continue;
            }
            if (in_single) {
                if (text[i] == '\'')
                    in_single = false;
                continue;
            }
            if (text[i] == '#')
                break;
            if (i + 2 < text.size() && text[i] == '"' && text[i + 1] == '"' && text[i + 2] == '"') {
                in_ml_double = true;
                i += 2;
            } else if (i + 2 < text.size() && text[i] == '\'' && text[i + 1] == '\'' && text[i + 2] == '\'') {
                in_ml_single = true;
                i += 2;
            } else if (text[i] == '"') {
                in_double = true;
            } else if (text[i] == '\'') {
                in_single = true;
            } else if (text[i] == '[') {
                ++bracket_depth;
            } else if (text[i] == ']' && bracket_depth > 0) {
                --bracket_depth;
            } else if (text[i] == '{') {
                ++brace_depth;
            } else if (text[i] == '}' && brace_depth > 0) {
                --brace_depth;
            }
        }
    }
};

// Strips a trailing comment from a TOML header line (outside quotes) so `[model_providers.foo] # note` parses cleanly.
std::string_view strip_toml_comment(std::string_view line)
{
    bool in_double = false;
    bool in_single = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (in_double) {
            if (c == '\\' && i + 1 < line.size())
                ++i;
            else if (c == '"')
                in_double = false;
        } else if (in_single) {
            if (c == '\'')
                in_single = false;
        } else {
            if (c == '"')
                in_double = true;
            else if (c == '\'')
                in_single = true;
            else if (c == '#')
                return trim_ascii(line.substr(0, i));
        }
    }
    return trim_ascii(line);
}

bool write_file_atomic(std::filesystem::path const& path, std::string_view content, bool owner_only)
{
    namespace fs = std::filesystem;
    std::error_code error;
    fs::create_directories(path.parent_path(), error);
    if (error)
        return false;
    static std::atomic<uint64_t> counter { 0 };
    auto temporary = path;
    temporary += ".new." + std::to_string(static_cast<long>(::getpid())) + "." + std::to_string(++counter);
    bool wrote = false;
    {
        std::ofstream file(temporary, std::ios::binary | std::ios::trunc);
        if (file) {
            file.write(content.data(), static_cast<std::streamsize>(content.size()));
            file.close();
            wrote = static_cast<bool>(file);
        }
    }
    if (!wrote) {
        fs::remove(temporary, error);
        return false;
    }
    if (owner_only)
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, error);
    fs::rename(temporary, path, error);
    if (error) {
        fs::remove(temporary, error);
        return false;
    }
    return true;
}

} // namespace

bool claude_settings_keeps_env_var(std::string_view name)
{
    if (name.empty())
        return false;
    static constexpr std::array<std::string_view, 8> kept_prefixes {
        "ANTHROPIC_",
        "CLAUDE_CODE_SKIP_",
        "AWS_",
        "CLOUD_ML_",
        "VERTEX_",
        "AZURE_",
        "HTTP_PROXY",
        "HTTPS_PROXY",
    };
    for (auto prefix : kept_prefixes) {
        if (name.starts_with(prefix))
            return true;
    }
    static constexpr std::array<std::string_view, 21> kept_names {
        "CLAUDE_CODE_USE_BEDROCK",
        "CLAUDE_CODE_USE_VERTEX",
        "CLAUDE_CODE_USE_FOUNDRY",
        "CLAUDE_CODE_OAUTH_TOKEN",
        "CLAUDE_CODE_MAX_OUTPUT_TOKENS",
        "CLAUDE_CODE_API_KEY_HELPER_TTL_MS",
        "CLAUDE_CODE_CLIENT_CERT",
        "CLAUDE_CODE_CLIENT_KEY",
        "CLAUDE_CODE_CLIENT_KEY_PASSPHRASE",
        "CLAUDE_CODE_DISABLE_NONESSENTIAL_TRAFFIC",
        "NO_PROXY",
        "ALL_PROXY",
        "http_proxy",
        "https_proxy",
        "no_proxy",
        "all_proxy",
        "NODE_EXTRA_CA_CERTS",
        "SSL_CERT_FILE",
        "SSL_CERT_DIR",
        "GOOGLE_CLOUD_PROJECT",
        "GOOGLE_APPLICATION_CREDENTIALS",
    };
    return std::find(kept_names.begin(), kept_names.end(), name) != kept_names.end();
}

Json claude_settings_for_pane(std::optional<std::string_view> user_settings_json)
{
    auto settings = Json::object();
    if (user_settings_json) {
        if (auto parsed = Json::parse(*user_settings_json); parsed && parsed->is_object()) {
            static constexpr std::array<std::string_view, 7> string_keys {
                "model",
                "apiKeyHelper",
                "awsAuthRefresh",
                "awsCredentialExport",
                "gcpAuthRefresh",
                "forceLoginMethod",
                "forceLoginOrgUUID",
            };
            for (auto key : string_keys) {
                if (auto value = parsed->string_at(key); value && !value->empty())
                    settings.set(std::string(key), Json::string(*value));
            }
            if (auto const* available = parsed->find("availableModels"); available && available->is_array()) {
                auto filtered = Json::array();
                for (auto const& item : available->items()) {
                    if (item.is_string() && !item.as_string().empty())
                        filtered.append(item);
                }
                if (!filtered.items().empty())
                    settings.set("availableModels", std::move(filtered));
            }
            if (auto const* overrides = parsed->find("modelOverrides"); overrides && overrides->is_object()) {
                auto filtered = Json::object();
                for (auto const& [k, v] : overrides->members()) {
                    if (v.is_string())
                        filtered.set(k, v);
                }
                if (!filtered.members().empty())
                    settings.set("modelOverrides", std::move(filtered));
            }
            if (auto const* env = parsed->find("env"); env && env->is_object()) {
                auto filtered = Json::object();
                for (auto const& [k, v] : env->members()) {
                    if (v.is_string() && claude_settings_keeps_env_var(k))
                        filtered.set(k, v);
                }
                if (!filtered.members().empty())
                    settings.set("env", std::move(filtered));
            }
        }
    }
    // NB: Always enforced: pane conversations stay out of claude.ai Remote Control, and personal hooks never run.
    settings.set("remoteControlAtStartup", Json::boolean(false));
    settings.set("disableAllHooks", Json::boolean(true));
    return settings;
}

Json load_claude_settings_for_pane(std::string_view home, std::string_view claude_config_dir)
{
    namespace fs = std::filesystem;
    fs::path dir;
    if (!claude_config_dir.empty())
        dir = fs::path(std::string(claude_config_dir));
    else if (!home.empty())
        dir = fs::path(std::string(home)) / ".claude";
    else
        return claude_settings_for_pane(std::nullopt);
    auto text = read_small_file(dir / "settings.json");
    if (!text)
        return claude_settings_for_pane(std::nullopt);
    return claude_settings_for_pane(std::string_view(*text));
}

std::string filter_codex_config_toml(std::string_view user_toml, std::vector<std::string> const& disabled_skill_paths)
{
    enum class SectionKind {
        TopLevel,
        ModelProviders,
        Profile,
        Drop,
    };

    std::vector<std::string> root_lines;
    std::vector<std::string> section_blocks;
    SectionKind section = SectionKind::TopLevel;
    std::string pending_header;
    std::vector<std::string> current_section_lines;

    auto flush_section = [&] {
        if (pending_header.empty() || current_section_lines.empty()) {
            pending_header.clear();
            current_section_lines.clear();
            return;
        }
        std::string block = pending_header + "\n";
        for (auto const& line : current_section_lines)
            block += line + "\n";
        section_blocks.push_back(std::move(block));
        pending_header.clear();
        current_section_lines.clear();
    };

    TomlValueState value_state;
    bool keeping_multiline = false;
    bool keeping_in_root = false;

    size_t pos = 0;
    while (pos < user_toml.size()) {
        size_t end = user_toml.find('\n', pos);
        if (end == std::string_view::npos)
            end = user_toml.size();
        auto raw_line = user_toml.substr(pos, end - pos);
        if (!raw_line.empty() && raw_line.back() == '\r')
            raw_line.remove_suffix(1);
        pos = end < user_toml.size() ? end + 1 : end;

        if (value_state.is_open()) {
            value_state.feed(raw_line);
            if (keeping_multiline) {
                if (keeping_in_root)
                    root_lines.emplace_back(raw_line);
                else
                    current_section_lines.emplace_back(raw_line);
            }
            continue;
        }

        auto trimmed = trim_ascii(raw_line);
        if (trimmed.empty() || trimmed.starts_with('#'))
            continue;

        // Section header: [table] or [[array_of_tables]]
        if (trimmed.starts_with('[')) {
            flush_section();
            auto header = strip_toml_comment(trimmed);
            bool is_array_table = header.starts_with("[[") && header.ends_with("]]") && header.size() > 4;
            bool is_table = !is_array_table && header.starts_with('[') && header.ends_with(']') && header.size() > 2;
            if (!is_table) {
                // Array-of-tables (e.g. [[skills.config]]) are never kept from user config.
                section = SectionKind::Drop;
                continue;
            }
            auto inner = header.substr(1, header.size() - 2);
            auto segments = parse_toml_key_path(inner);
            if (segments.empty()) {
                section = SectionKind::Drop;
            } else if (segments[0] == "model_providers") {
                section = SectionKind::ModelProviders;
                pending_header = std::string(header);
            } else if (segments[0] == "profiles" && segments.size() == 2) {
                section = SectionKind::Profile;
                pending_header = std::string(header);
            } else {
                section = SectionKind::Drop;
            }
            continue;
        }

        // Assignment: key = value
        auto eq = find_toml_equals(raw_line);
        if (eq == std::string_view::npos)
            continue;
        auto key_segments = parse_toml_key_path(raw_line.substr(0, eq));
        auto value_part = raw_line.substr(eq + 1);
        value_state = {};
        value_state.feed(value_part);

        bool keep = false;
        if (!key_segments.empty()) {
            switch (section) {
            case SectionKind::TopLevel:
                if (key_segments[0] == "model_providers")
                    keep = true;
                else if (key_segments.size() == 1)
                    keep = is_safe_codex_key(key_segments[0]);
                else if (key_segments[0] == "profiles" && key_segments.size() == 3)
                    keep = is_safe_codex_key(key_segments[2]);
                break;
            case SectionKind::ModelProviders:
                keep = true;
                break;
            case SectionKind::Profile:
                keep = key_segments.size() == 1 && is_safe_codex_key(key_segments[0]);
                break;
            case SectionKind::Drop:
                keep = false;
                break;
            }
        }
        keeping_multiline = keep;
        keeping_in_root = (section == SectionKind::TopLevel);
        if (keep) {
            if (keeping_in_root)
                root_lines.emplace_back(raw_line);
            else
                current_section_lines.emplace_back(raw_line);
        }
    }
    flush_section();

    // NB: Root keys (project_doc_max_bytes and kept top-level settings) must come before any [section] header in TOML.
    std::string out = "# Generated by Superbird for its AI pane.\n";
    out += "project_doc_max_bytes = 0\n";
    for (auto const& line : root_lines)
        out += line + "\n";

    for (auto const& block : section_blocks) {
        out += "\n";
        out += block;
    }

    out += "\n[features]\n";
    out += "plugins = false\n";
    out += "apps = false\n";

    for (auto const& skill_path : disabled_skill_paths) {
        if (skill_path.empty())
            continue;
        out += "\n[[skills.config]]\n";
        out += "path = " + toml_basic_string(skill_path) + "\n";
        out += "enabled = false\n";
    }
    return out;
}

std::vector<std::string> discover_host_skill_files(std::string_view home)
{
    namespace fs = std::filesystem;
    if (home.empty())
        return {};
    std::error_code error;
    auto root = fs::path(std::string(home)) / ".agents" / "skills";
    if (!fs::exists(root, error) || !fs::is_directory(root, error))
        return {};
    std::set<std::string> found;
    std::set<std::string> visited_dirs;
    auto walk = [&](auto&& self, fs::path const& dir, int depth) -> void {
        if (depth > MAX_HOST_SKILL_DEPTH || found.size() >= MAX_HOST_SKILLS)
            return;
        std::error_code dir_error;
        auto canon_dir = fs::canonical(dir, dir_error);
        if (dir_error || !visited_dirs.insert(canon_dir.string()).second)
            return;
        for (auto it = fs::directory_iterator(dir, fs::directory_options::skip_permission_denied, dir_error);
             !dir_error && it != fs::directory_iterator() && found.size() < MAX_HOST_SKILLS;
             it.increment(dir_error)) {
            auto const& entry_path = it->path();
            std::error_code entry_error;
            if (entry_path.filename() == "SKILL.md") {
                auto canon = fs::canonical(entry_path, entry_error);
                if (!entry_error && fs::is_regular_file(canon, entry_error))
                    found.insert(canon.string());
                continue;
            }
            if (fs::is_directory(entry_path, entry_error))
                self(self, entry_path, depth + 1);
        }
    };
    walk(walk, root, 0);
    return { found.begin(), found.end() };
}

std::string prepare_isolated_codex_home(std::string_view ai_folder, std::string_view home, std::string_view user_codex_home)
{
    namespace fs = std::filesystem;
    if (ai_folder.empty())
        return {};
    std::error_code error;
    auto pane_home = fs::path(std::string(ai_folder)) / ".superbird" / "codex";
    fs::create_directories(pane_home, error);
    if (error)
        return {};
    fs::permissions(pane_home, fs::perms::owner_all, fs::perm_options::replace, error);
    error.clear();

    // Never keep stray instruction files inside the isolated CODEX_HOME.
    for (auto const* stray : { "AGENTS.md", "AGENTS.override.md" }) {
        fs::remove(pane_home / stray, error);
        error.clear();
    }

    fs::path source_home;
    if (!user_codex_home.empty())
        source_home = fs::path(std::string(user_codex_home));
    else if (!home.empty())
        source_home = fs::path(std::string(home)) / ".codex";

    // Keep login by symlinking the person's auth.json when present; remove a dangling symlink if they signed out.
    if (!source_home.empty()) {
        auto source_auth = source_home / "auth.json";
        auto pane_auth = pane_home / "auth.json";
        auto source_canon = fs::weakly_canonical(source_auth, error);
        error.clear();
        auto pane_canon = fs::weakly_canonical(pane_auth, error);
        error.clear();
        if (source_canon != pane_canon) {
            auto pane_status = fs::symlink_status(pane_auth, error);
            bool pane_exists = !error && fs::exists(pane_status);
            bool pane_is_symlink = !error && fs::is_symlink(pane_status);
            error.clear();
            bool source_exists = fs::is_regular_file(source_auth, error);
            error.clear();
            if (source_exists) {
                if (!pane_exists || pane_is_symlink) {
                    if (pane_is_symlink) {
                        fs::remove(pane_auth, error);
                        error.clear();
                    }
                    fs::create_symlink(source_auth, pane_auth, error);
                    if (error) {
                        error.clear();
                        fs::copy_file(source_auth, pane_auth, fs::copy_options::overwrite_existing, error);
                        fs::permissions(pane_auth, fs::perms::owner_read | fs::perms::owner_write, fs::perm_options::replace, error);
                    }
                }
            } else if (pane_is_symlink) {
                fs::remove(pane_auth, error);
                error.clear();
            }
        }
    }

    std::string user_toml;
    if (!source_home.empty()) {
        if (auto loaded = read_small_file(source_home / "config.toml"))
            user_toml = std::move(*loaded);
    }
    auto disabled_skills = discover_host_skill_files(home);
    auto filtered = filter_codex_config_toml(user_toml, disabled_skills);
    if (!write_file_atomic(pane_home / "config.toml", filtered, true))
        return {};
    return pane_home.string();
}

}
