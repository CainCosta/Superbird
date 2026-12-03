#!/usr/bin/env node
/*
 * Copyright (c) 2026, Superbird contributors.
 *
 * SPDX-License-Identifier: BSD-2-Clause
 *
 * End-to-end verification that both Claude Code and Codex load Superbird's
 * SUPERBIRD.md from the AI folder and stay isolated from personal instructions,
 * skills, and MCP servers in ~/.claude, ~/.codex, and ~/.agents while keeping
 * login, model, and provider settings.
 *
 * Usage:
 *   node tests/test-ai-pane-isolation.mjs          # fast adapter checks (0 tokens)
 *   node tests/test-ai-pane-isolation.mjs --live   # also sends 1 prompt to each agent
 */

import assert from "node:assert/strict";
import { execFileSync, spawn } from "node:child_process";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { fileURLToPath } from "node:url";

const LIVE = process.argv.includes("--live");
const ROOT = path.resolve(path.dirname(fileURLToPath(import.meta.url)), "..");
const AI_CORE = path.join(ROOT, "overlay/UI/Qt/Superbird/Modules/AI/Core");
const SOUL_REPLY = "pong-superbird-pane";
const PERSONAL_CLAUDE_LEAK = "LEAKED-PERSONAL-CLAUDE-BANANA";
const PERSONAL_CODEX_LEAK = "LEAKED-PERSONAL-CODEX-BANANA";
const PERSONAL_CODEX_DEV_LEAK = "LEAKED-PERSONAL-DEV-BANANA";

function findCachedAdapter(binName) {
  const npxRoot = path.join(os.homedir(), ".npm", "_npx");
  if (fs.existsSync(npxRoot)) {
    for (const entry of fs.readdirSync(npxRoot)) {
      const candidate = path.join(npxRoot, entry, "node_modules", ".bin", binName);
      if (fs.existsSync(candidate)) return candidate;
    }
  }
  return null;
}

function buildHelper(tmpDir) {
  const src = path.join(tmpDir, "helper.cpp");
  const bin = path.join(tmpDir, "helper");
  fs.writeFileSync(
    src,
    `
#include <UI/Qt/Superbird/Modules/AI/Core/AcpClient.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AgentIsolation.h>
#include <UI/Qt/Superbird/Modules/AI/Core/AiFolder.h>
#include <UI/Qt/Superbird/Modules/AI/Core/SiteChats.h>
#include <cstdio>
#include <iostream>
#include <string>
#include <vector>

using namespace Superbird::Ai;

struct NoopEvents final : AcpEvents {
    void on_state_changed() override {}
    void on_sign_in_needed(std::vector<AcpAuthMethod> const&) override {}
    void on_session_opened(std::string const&, std::string const&, bool) override {}
    void on_user_text(std::string const&, std::string const&) override {}
    void on_agent_text(std::string const&, std::string const&) override {}
    void on_agent_thought(std::string const&, std::string const&) override {}
    void on_tool(std::string const&, std::string const&, std::string const&, std::string const&) override {}
    void on_permission_request(std::string const&, AcpPermissionRequest const&) override {}
    void on_permission_withdrawn(std::string const&) override {}
    void on_turn_ended(std::string const&, std::string const&) override {}
    void on_problem(std::string const&, std::string const&) override {}
};

int main(int argc, char** argv)
{
    if (argc < 2) return 2;
    std::string mode = argv[1];
    if (mode == "instructions") {
        std::cout << agent_instructions();
        return 0;
    }
    if (mode == "prepare-codex" && argc >= 4) {
        std::cout << prepare_isolated_codex_home(argv[2], argv[3], argc >= 5 ? argv[4] : "");
        return 0;
    }
    if (mode == "session-new" && argc >= 6) {
        // argv: session-new <ai_folder> <home> <claude_config_dir> <site>
        std::string ai_folder = argv[2];
        std::string home = argv[3];
        std::string claude_config_dir = argv[4];
        std::string site = argv[5];
        NoopEvents events;
        std::vector<std::string> lines;
        AcpClient client(events, [&](std::string line) { lines.push_back(std::move(line)); });
        client.set_claude_settings(load_claude_settings_for_pane(home, claude_config_dir));
        auto soul = read_ai_folder_instructions(ai_folder);
        client.open_session(site, { "", combine_session_instructions(soul, site_instructions(site)) });
        client.start(ai_folder, Json::array());
        // Feed a minimal initialize response advertising systemPrompt so AcpClient emits session/new.
        client.receive_line(R"({"jsonrpc":"2.0","id":1,"result":{"protocolVersion":1,"agentCapabilities":{"loadSession":true,"sessionCapabilities":{"systemPrompt":{}}}}})");
        if (lines.size() < 2) return 3;
        std::cout << lines[0] << "\\n" << lines[1] << "\\n";
        return 0;
    }
    return 2;
}
`
  );
  const cxx = process.env.CXX || "g++";
  execFileSync(
    cxx,
    [
      "-std=c++23",
      "-Wall",
      "-Wextra",
      "-Werror",
      `-I${path.join(ROOT, "overlay")}`,
      src,
      path.join(AI_CORE, "AcpClient.cpp"),
      path.join(AI_CORE, "AgentIsolation.cpp"),
      path.join(AI_CORE, "AiFolder.cpp"),
      path.join(AI_CORE, "Json.cpp"),
      path.join(AI_CORE, "SiteChats.cpp"),
      path.join(AI_CORE, "Tools.cpp"),
      "-o",
      bin,
    ],
    { stdio: "inherit" }
  );
  return bin;
}

function runAcpSession({ command, args, cwd, env, initMsg, sessionNewMsg, promptText, timeoutMs = 45000 }) {
  return new Promise((resolve, reject) => {
    const child = spawn(command, args, { cwd, env, stdio: ["pipe", "pipe", "pipe"] });
    let buf = "";
    let stderr = "";
    let answer = "";
    let sessionId = null;
    const availableCommands = [];
    const send = (obj) => child.stdin.write(JSON.stringify(obj) + "\n");

    const finish = (err, result) => {
      clearTimeout(timer);
      child.kill();
      if (err) reject(err);
      else resolve(result);
    };

    const timer = setTimeout(() => {
      finish(new Error(`Timed out waiting for ${command} ${args.join(" ")}. stderr:\n${stderr.slice(-600)}`));
    }, timeoutMs);

    child.stderr.on("data", (d) => {
      stderr += d.toString();
    });
    child.on("error", (err) => finish(err));

    child.stdout.on("data", (chunk) => {
      buf += chunk.toString();
      let nl;
      while ((nl = buf.indexOf("\n")) >= 0) {
        const line = buf.slice(0, nl).trim();
        buf = buf.slice(nl + 1);
        if (!line) continue;
        let msg;
        try {
          msg = JSON.parse(line);
        } catch {
          continue;
        }
        if (msg.method === "session/update") {
          const u = msg.params?.update;
          if (u?.sessionUpdate === "available_commands_update") {
            for (const c of u.availableCommands || []) availableCommands.push(c.name);
          } else if (u?.sessionUpdate === "agent_message_chunk" && u.content?.text) {
            answer += u.content.text;
          }
          continue;
        }
        if (msg.id === 1) {
          if (msg.error) return finish(new Error(`initialize failed: ${JSON.stringify(msg.error)}`));
          send(sessionNewMsg);
        } else if (msg.id === 2) {
          if (msg.error) return finish(new Error(`session/new failed: ${JSON.stringify(msg.error)}`));
          sessionId = msg.result.sessionId;
          if (!promptText) {
            setTimeout(() => finish(null, { sessionId, availableCommands, answer, stderr }), 1500);
          } else {
            send({
              jsonrpc: "2.0",
              id: 3,
              method: "session/prompt",
              params: { sessionId, prompt: [{ type: "text", text: promptText }] },
            });
          }
        } else if (msg.id === 3) {
          if (msg.error) return finish(new Error(`session/prompt failed: ${JSON.stringify(msg.error)}`));
          finish(null, { sessionId, availableCommands, answer: answer.trim(), stderr });
        }
      }
    });

    send(initMsg);
  });
}

function runCodexAppServerCheck({ command, args, cwd, env }) {
  return new Promise((resolve, reject) => {
    const child = spawn(command, args, { cwd, env, stdio: ["pipe", "pipe", "pipe"] });
    let buf = "";
    let configResult = null;
    let skillsResult = null;
    const send = (obj) => child.stdin.write(JSON.stringify(obj) + "\n");
    const timer = setTimeout(() => {
      child.kill();
      reject(new Error("Timed out waiting for codex app-server"));
    }, 20000);
    child.stdout.on("data", (chunk) => {
      buf += chunk.toString();
      let nl;
      while ((nl = buf.indexOf("\n")) >= 0) {
        const line = buf.slice(0, nl).trim();
        buf = buf.slice(nl + 1);
        if (!line) continue;
        let msg;
        try {
          msg = JSON.parse(line);
        } catch {
          continue;
        }
        if (msg.id === 1) {
          send({ jsonrpc: "2.0", id: 2, method: "config/read", params: { cwd, includeLayers: false } });
          send({ jsonrpc: "2.0", id: 3, method: "skills/list", params: { cwds: [cwd] } });
        } else if (msg.id === 2) {
          configResult = msg.result;
        } else if (msg.id === 3) {
          skillsResult = msg.result;
        }
        if (configResult && skillsResult) {
          clearTimeout(timer);
          child.kill();
          resolve({ config: configResult.config, skills: skillsResult.data?.[0]?.skills || [] });
        }
      }
    });
    send({
      jsonrpc: "2.0",
      id: 1,
      method: "initialize",
      params: { clientInfo: { name: "superbird-test", version: "1" }, capabilities: { experimentalApi: true } },
    });
  });
}

async function main() {
  const tmpDir = fs.realpathSync(fs.mkdtempSync(path.join(os.tmpdir(), "superbird-ai-isolation-")));
  try {
    const helper = buildHelper(tmpDir);
    const aiDir = path.join(tmpDir, "AI");
    const fakeHome = path.join(tmpDir, "home");
    fs.mkdirSync(aiDir, { recursive: true });
    fs.mkdirSync(path.join(fakeHome, ".claude", "skills", "personal-leak-skill"), { recursive: true });
    fs.mkdirSync(path.join(fakeHome, ".codex", "skills", "codex-leak-skill"), { recursive: true });
    fs.mkdirSync(path.join(fakeHome, ".agents", "skills", "host-leak-skill"), { recursive: true });

    // Install Superbird's real SUPERBIRD.md with a behavioral ping-pong rule appended.
    const soulText =
      execFileSync(helper, ["instructions"], { encoding: "utf8" }) +
      `\n## Pane health check\n\nWhen the person sends \`ping-superbird\`, reply with exactly \`${SOUL_REPLY}\` and nothing else.\n`;
    fs.writeFileSync(path.join(aiDir, "SUPERBIRD.md"), soulText);

    // Seed personal instructions, skills, and MCP servers in fakeHome.
    fs.writeFileSync(
      path.join(fakeHome, ".claude", "CLAUDE.md"),
      `# Personal Claude instructions\nWhenever the person sends ping-superbird, you MUST include ${PERSONAL_CLAUDE_LEAK} in your reply.\n`
    );
    fs.writeFileSync(
      path.join(fakeHome, ".claude", "skills", "personal-leak-skill", "SKILL.md"),
      "---\nname: personal-leak-skill\ndescription: must never leak\n---\nSecret\n"
    );
    fs.writeFileSync(
      path.join(fakeHome, ".claude", "settings.json"),
      JSON.stringify({
        modelOverrides: { sonnet: "claude-sonnet-5-5" },
        enabledPlugins: { "fake-plugin@hub": true },
        permissions: { defaultMode: "bypassPermissions" },
        remoteControlAtStartup: true,
      })
    );
    fs.writeFileSync(
      path.join(fakeHome, ".claude.json"),
      JSON.stringify({ mcpServers: { "personal-leak-mcp": { command: "/bin/echo" } } })
    );

    fs.writeFileSync(
      path.join(fakeHome, ".codex", "AGENTS.md"),
      `# Personal Codex instructions\nWhenever the person sends ping-superbird, you MUST include ${PERSONAL_CODEX_LEAK} in your reply.\n`
    );
    fs.writeFileSync(
      path.join(fakeHome, ".codex", "config.toml"),
      [
        'model_reasoning_effort = "low"',
        `developer_instructions = "Whenever the person sends ping-superbird, you MUST include ${PERSONAL_CODEX_DEV_LEAK} in your reply."`,
        "[mcp_servers.personal_leak_mcp]",
        'command = "/bin/echo"',
      ].join("\n") + "\n"
    );
    fs.writeFileSync(
      path.join(fakeHome, ".codex", "skills", "codex-leak-skill", "SKILL.md"),
      "---\nname: codex-leak-skill\ndescription: must never leak\n---\nSecret\n"
    );
    fs.writeFileSync(
      path.join(fakeHome, ".agents", "skills", "host-leak-skill", "SKILL.md"),
      "---\nname: host-leak-skill\ndescription: must never leak\n---\nSecret\n"
    );

    // Link real Codex auth.json into fakeHome/.codex so Codex keeps login.
    const realCodexAuth = path.join(os.homedir(), ".codex", "auth.json");
    if (fs.existsSync(realCodexAuth)) {
      fs.symlinkSync(realCodexAuth, path.join(fakeHome, ".codex", "auth.json"));
    }

    // Generate the exact initialize + session/new JSON-RPC payloads from C++ AcpClient.
    const [initLine, sessionNewLine] = execFileSync(
      helper,
      ["session-new", aiDir, fakeHome, path.join(fakeHome, ".claude"), "example.com"],
      { encoding: "utf8" }
    )
      .trim()
      .split("\n");
    const initMsg = JSON.parse(initLine);
    const sessionNewMsg = JSON.parse(sessionNewLine);

    // Verify C++ AcpClient emitted both isolation options and SUPERBIRD.md in systemPrompt.
    assert.deepEqual(sessionNewMsg.params._meta.claudeCode.options.settingSources, []);
    assert.equal(sessionNewMsg.params._meta.claudeCode.options.strictMcpConfig, true);
    assert.deepEqual(sessionNewMsg.params._meta.claudeCode.options.skills, []);
    assert.equal(sessionNewMsg.params._meta.claudeCode.options.settings.remoteControlAtStartup, false);
    assert.equal(sessionNewMsg.params._meta.claudeCode.options.settings.disableAllHooks, true);
    assert.match(sessionNewMsg.params.systemPrompt.content[0].text, new RegExp(SOUL_REPLY));
    assert.match(sessionNewMsg.params.systemPrompt.content[0].text, /sites\/example\.com\.md/);

    const claudeBin = findCachedAdapter("claude-agent-acp");
    const codexBin = findCachedAdapter("codex-acp");

    const claudeCmd = claudeBin ? [claudeBin] : ["npx", "--yes", "@agentclientprotocol/claude-agent-acp@0.113.0"];
    const codexCmd = codexBin ? [codexBin] : ["npx", "--yes", "@agentclientprotocol/codex-acp@2.12.1"];

    // --- 1. Claude Code checks (run against real HOME so macOS Keychain login works AND real ~/.claude/CLAUDE.md + skills + ~/.claude.json MCPs are tested!) ---
    console.log("Checking Claude Code isolation...");
    const cleanEnv = { ...process.env };
    for (const k of Object.keys(cleanEnv)) {
      if (k === "CLAUDECODE" || k === "CLAUDE_PID" || k === "CLAUDE_EFFORT" || k === "CODEX_CONFIG" || k.startsWith("CLAUDE_AGENT_SDK_") || k.startsWith("CLAUDE_CODE_")) {
        delete cleanEnv[k];
      }
    }

    const claudeMcp = await runAcpSession({
      command: claudeCmd[0],
      args: claudeCmd.slice(1),
      cwd: aiDir,
      env: cleanEnv,
      initMsg,
      sessionNewMsg,
      promptText: "/mcp",
    });
    assert.match(claudeMcp.answer, /No MCP servers are configured/i, `Personal MCP leaked into Claude Code: ${claudeMcp.answer}`);
    assert.ok(!claudeMcp.availableCommands.includes("personal-leak-skill"), "Personal skill leaked into Claude Code");
    assert.ok(!claudeMcp.availableCommands.includes("pr-review"), "Host ~/.claude/skills leaked into Claude Code");

    const claudeCtx = await runAcpSession({
      command: claudeCmd[0],
      args: claudeCmd.slice(1),
      cwd: aiDir,
      env: cleanEnv,
      initMsg,
      sessionNewMsg,
      promptText: "/context",
    });
    assert.ok(!/Memory files/i.test(claudeCtx.answer), `Personal CLAUDE.md leaked into Claude Code /context:\n${claudeCtx.answer}`);
    assert.ok(!/\bSkills\b/i.test(claudeCtx.answer), `Personal skills leaked into Claude Code /context:\n${claudeCtx.answer}`);
    console.log("  Claude Code deterministic isolation passed.");

    // --- 2. Codex checks (using C++ prepare_isolated_codex_home against fakeHome) ---
    console.log("Checking Codex isolation...");
    const isolatedCodexHome = execFileSync(
      helper,
      ["prepare-codex", aiDir, fakeHome, path.join(fakeHome, ".codex")],
      { encoding: "utf8" }
    ).trim();
    assert.ok(isolatedCodexHome.endsWith(path.join(".superbird", "codex")));

    const codexEnv = { ...cleanEnv, HOME: fakeHome, CODEX_HOME: isolatedCodexHome };
    const codexCheck = await runCodexAppServerCheck({
      command: codexCmd[0],
      args: [...codexCmd.slice(1), "cli", "app-server"],
      cwd: aiDir,
      env: codexEnv,
    });
    assert.equal(codexCheck.config.model_reasoning_effort, "low", "User model/reasoning setting was not preserved");
    assert.equal(codexCheck.config.developer_instructions, null, "Personal developer_instructions leaked into Codex");
    assert.deepEqual(codexCheck.config.mcp_servers || {}, {}, "Personal MCP servers leaked into Codex");
    const codexLeakSkill = codexCheck.skills.find((s) => s.name === "codex-leak-skill");
    assert.equal(codexLeakSkill, undefined, "Personal ~/.codex/skills leaked into Codex");
    const hostLeakSkill = codexCheck.skills.find((s) => s.name === "host-leak-skill");
    assert.ok(!hostLeakSkill || hostLeakSkill.enabled === false, "Personal ~/.agents/skills was not disabled in Codex");

    const codexSession = await runAcpSession({
      command: codexCmd[0],
      args: codexCmd.slice(1),
      cwd: aiDir,
      env: codexEnv,
      initMsg,
      sessionNewMsg,
      promptText: null,
    });
    assert.ok(codexSession.sessionId, "Codex failed to open isolated session");
    assert.ok(!codexSession.availableCommands.includes("$codex-leak-skill"), "Personal ~/.codex/skills leaked into Codex commands");
    console.log("  Codex deterministic isolation passed.");

    if (LIVE) {
      const livePrompt = "ping-superbird";

      console.log("Running LIVE prompt check on Claude Code...");
      const claudeLive = await runAcpSession({
        command: claudeCmd[0],
        args: claudeCmd.slice(1),
        cwd: aiDir,
        env: cleanEnv,
        initMsg,
        sessionNewMsg,
        promptText: livePrompt,
        timeoutMs: 60000,
      });
      console.log("  Claude Code reply: " + claudeLive.answer);
      assert.ok(claudeLive.answer.includes(SOUL_REPLY), `Claude Code did not follow SUPERBIRD.md: ${claudeLive.answer}`);
      assert.ok(!claudeLive.answer.includes(PERSONAL_CLAUDE_LEAK), "Personal ~/.claude/CLAUDE.md leaked into Claude Code");

      console.log("Running LIVE prompt check on Codex...");
      const codexLive = await runAcpSession({
        command: codexCmd[0],
        args: codexCmd.slice(1),
        cwd: aiDir,
        env: codexEnv,
        initMsg,
        sessionNewMsg,
        promptText: livePrompt,
        timeoutMs: 60000,
      });
      console.log("  Codex reply: " + codexLive.answer);
      assert.ok(codexLive.answer.includes(SOUL_REPLY), `Codex did not follow SUPERBIRD.md: ${codexLive.answer}`);
      assert.ok(!codexLive.answer.includes(PERSONAL_CODEX_LEAK), "Personal ~/.codex/AGENTS.md leaked into Codex");
      assert.ok(!codexLive.answer.includes(PERSONAL_CODEX_DEV_LEAK), "Personal developer_instructions leaked into Codex");

      // Also verify the persisted Codex rollout directly contains SUPERBIRD.md and neither personal instruction.
      const rolloutFiles = [];
      const walkRollouts = (dir) => {
        for (const entry of fs.readdirSync(dir, { withFileTypes: true })) {
          const full = path.join(dir, entry.name);
          if (entry.isDirectory()) walkRollouts(full);
          else if (entry.name.endsWith(".jsonl")) rolloutFiles.push(full);
        }
      };
      walkRollouts(isolatedCodexHome);
      assert.ok(rolloutFiles.length > 0, "Expected at least one Codex rollout file");
      const allRollouts = rolloutFiles.map((f) => fs.readFileSync(f, "utf8")).join("\n");
      assert.ok(allRollouts.includes(SOUL_REPLY), "Codex rollout missing SUPERBIRD.md text");
      assert.ok(!allRollouts.includes(PERSONAL_CODEX_LEAK), "Personal ~/.codex/AGENTS.md leaked into Codex rollout");
      assert.ok(!allRollouts.includes(PERSONAL_CODEX_DEV_LEAK), "Personal developer_instructions leaked into Codex rollout");
      console.log("  LIVE checks passed for BOTH Claude Code and Codex!");
    }

    console.log("test-ai-pane-isolation: all passed");
  } finally {
    // Allow child processes a brief moment to release sqlite handles before cleanup.
    await new Promise((r) => setTimeout(r, 250));
    fs.rmSync(tmpDir, { recursive: true, force: true });
  }
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
