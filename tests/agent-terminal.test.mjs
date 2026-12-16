import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { spawnSync } from "node:child_process";
import { fileURLToPath } from "node:url";

const sandbox = fs.mkdtempSync(path.join(os.tmpdir(), "winlook-agent-terminal-"));
try {
    process.env.LOCALAPPDATA = sandbox;
    process.env.CODEX_HOME = sandbox;
    const { default: status } = await import("../agent-status/status.cjs");
    const { WinLookAgentStatus } = await import("../agent-status/opencode.mjs");
    fs.mkdirSync(path.join(status.folder, "replies"), { recursive: true });
    const adapter = await WinLookAgentStatus({ client: {}, directory: sandbox });
    const id = "test-opencode";
    const emit = (type, data = {}) => adapter.event({ event: { type, properties: { sessionID: id, ...data } } });
    await emit("session.status", { status: { type: "busy" } });
    await emit("session.error", { error: { name: "APIError", data: { message: "You exceeded your current quota" } } });
    let item = status.previousStatus("OpenCode", id);
    assert.equal(item.state, "usage_limit");
    assert.ok(item.finished > 0);
    assert.ok(!JSON.stringify(item).includes("exceeded your current quota"));
    await emit("session.status", { status: { type: "busy" } });
    assert.equal(status.previousStatus("OpenCode", id).state, "working");
    await emit("session.error", { error: { name: "APIError", data: { message: "Too many requests", statusCode: 429 } } });
    assert.equal(status.previousStatus("OpenCode", id).state, "error", "rate throttling has no explicit quota evidence");
    await emit("session.error", { error: { name: "MessageAbortedError" } });
    assert.equal(status.previousStatus("OpenCode", id).state, "interrupted");

    const hook = fileURLToPath(new URL("../agent-status/hook.cjs", import.meta.url));
    const codexId = "test-codex";
    const put = (hook_event_name, extra = {}) => {
        const result = spawnSync(process.execPath, [hook, "codex"], {
            input: JSON.stringify({ hook_event_name, session_id: codexId, cwd: sandbox, ...extra }),
            encoding: "utf8", windowsHide: true,
        });
        assert.equal(result.status, 0, result.stderr);
        return status.previousStatus("Codex", codexId);
    };
    // A folder-only background prompt must not replace the real chat in the pill.
    for (const event of ["UserPromptSubmit", "Interrupt", "Stop", "SessionEnd"])
        assert.deepEqual(put(event), {});
    assert.equal(put("PreToolUse", { tool_name: "shell" }).state, "working");
    assert.equal(put("Stop").state, "done");
    const transcript_path = path.join(sandbox, "fixture.jsonl");
    item = put("UserPromptSubmit", { transcript_path });
    assert.equal(item.transcript, transcript_path);
    item = put("Stop", { error: { codex_error_info: "usage_limit_exceeded", message: "private detail" } });
    assert.equal(item.state, "usage_limit");
    assert.ok(!JSON.stringify(item).includes("private detail"));
    assert.equal(put("SessionEnd").state, "usage_limit");
    assert.equal(put("UserPromptSubmit").state, "working");
    assert.equal(put("Interrupt").state, "interrupted");

    const cursorId = "cursor-chat";
    const send = (hook_event_name, extra = {}) => {
        const result = spawnSync(process.execPath, [hook, "cursor"], {
            input: JSON.stringify({ hook_event_name, conversation_id: cursorId, workspace_roots: [sandbox], ...extra }),
            encoding: "utf8", windowsHide: true,
        });
        assert.equal(result.status, 0, result.stderr);
        return { output: result.stdout, status: status.previousStatus("Cursor", cursorId) };
    };
    let cursor = send("sessionStart", { session_id: cursorId });
    assert.equal(cursor.output.trim(), "{}");
    assert.equal(cursor.status.state, undefined);
    cursor = send("beforeSubmitPrompt", { prompt: "Review the patch\nsecret prompt body" });
    assert.equal(cursor.output.trim(), '{"continue":true}');
    assert.equal(cursor.status.state, "working");
    assert.equal(cursor.status.title, "Review the patch");
    assert.equal(cursor.status.activity, "Reading request");
    assert.equal(cursor.status.project, path.basename(sandbox));
    assert.ok(!JSON.stringify(cursor.status).includes("secret prompt body"));
    const cursorStarted = cursor.status.started;
    cursor = send("preToolUse", { tool_name: "Shell", tool_input: { command: "secret-command" } });
    assert.equal(cursor.output.trim(), '{"permission":"allow"}');
    assert.equal(cursor.status.activity, "Running a command");
    assert.equal(cursor.status.started, cursorStarted);
    assert.ok(!JSON.stringify(cursor.status).includes("secret-command"));
    cursor = send("afterAgentResponse", { text: "The patch is ready." });
    assert.equal(cursor.status.state, "working");
    assert.equal(cursor.status.preview, "The patch is ready.");
    cursor = send("stop", { status: "completed" });
    assert.equal(cursor.output.trim(), "{}");
    assert.equal(cursor.status.state, "done");
    assert.equal(cursor.status.preview, "The patch is ready.");
    assert.equal(cursor.status.title, "Review the patch");
    assert.ok(cursor.status.finished >= cursorStarted);
    cursor = send("sessionEnd", { reason: "completed", session_id: cursorId });
    assert.equal(cursor.status.state, "done");
    cursor = send("beforeSubmitPrompt", { prompt: "A later prompt" });
    assert.equal(cursor.status.title, "Review the patch");
    assert.ok(cursor.status.started > cursorStarted);
    assert.equal(cursor.status.preview, undefined);
    cursor = send("stop", { status: "aborted" });
    assert.equal(cursor.status.state, "interrupted");

    const setup = fileURLToPath(new URL("../agent-status/setup.mjs", import.meta.url));
    const cursorHome = path.join(sandbox, "cursor-home");
    const hooksFile = path.join(cursorHome, ".cursor", "hooks.json");
    fs.mkdirSync(path.dirname(hooksFile), { recursive: true });
    fs.writeFileSync(hooksFile, JSON.stringify({ version: 1, hooks: { stop: [{ command: "node ./keep-me.js" }] } }, null, 2));
    const runSetup = mode => spawnSync(process.execPath, [setup, mode, "cursor"], {
        encoding: "utf8", windowsHide: true,
        env: { ...process.env, USERPROFILE: cursorHome, HOME: cursorHome, LOCALAPPDATA: sandbox },
    });
    let setupResult = runSetup("connect");
    assert.equal(setupResult.status, 0, setupResult.stderr + setupResult.stdout);
    const saved = JSON.parse(fs.readFileSync(hooksFile, "utf8"));
    assert.equal(saved.hooks.stop[0].command, "node ./keep-me.js");
    const installed = saved.hooks.stop.filter(entry => String(entry.command).includes("hook.cjs"));
    assert.equal(installed.length, 1);
    assert.match(installed[0].command, /^\S+ "[^"]*hook\.cjs" cursor$/);
    const viaPowerShell = spawnSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-Command", installed[0].command], {
        input: JSON.stringify({ hook_event_name: "stop", conversation_id: "powershell", status: "completed",
            workspace_roots: [sandbox] }),
        encoding: "utf8", windowsHide: true, env: { ...process.env, LOCALAPPDATA: sandbox },
    });
    assert.equal(viaPowerShell.status, 0, viaPowerShell.stderr);
    assert.equal(viaPowerShell.stdout.trim(), "{}");
    for (const event of ["sessionStart", "beforeSubmitPrompt", "preToolUse", "afterAgentResponse", "stop"])
        assert.equal(saved.hooks[event].filter(entry => String(entry.command).includes("hook.cjs")).length, 1);
    setupResult = runSetup("connect");
    assert.equal(setupResult.status, 0, setupResult.stderr);
    assert.equal(JSON.parse(fs.readFileSync(hooksFile, "utf8")).hooks.stop.filter(entry => String(entry.command).includes("hook.cjs")).length, 1);
    setupResult = runSetup("verify");
    assert.equal(setupResult.status, 0, setupResult.stderr + setupResult.stdout);
    assert.equal(JSON.parse(setupResult.stdout)[0].ok, true);
    const launched = spawnSync(installed[0].command, {
        input: JSON.stringify({ hook_event_name: "beforeSubmitPrompt", conversation_id: "from-setup",
            prompt: "From the installed command\nsecret body", workspace_roots: [sandbox] }),
        encoding: "utf8", windowsHide: true, shell: true,
        env: { ...process.env, LOCALAPPDATA: sandbox },
    });
    assert.equal(launched.status, 0, launched.stderr);
    assert.equal(launched.stdout.trim(), '{"continue":true}');
    const installedStatus = status.previousStatus("Cursor", "from-setup");
    assert.equal(installedStatus.title, "From the installed command");
    assert.ok(!JSON.stringify(installedStatus).includes("secret body"));
    console.log("Codex/OpenCode/Cursor terminal adapter cases passed.");
} finally {
    fs.rmSync(sandbox, { recursive: true, force: true });
}
