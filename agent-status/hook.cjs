const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const { publish, connected, previousStatus, toolActivity, terminalError } = require("./status.cjs");

function codexTitle(id) {
    const index = path.join(process.env.CODEX_HOME || path.join(os.homedir(), ".codex"), "session_index.jsonl");
    try {
        const fd = fs.openSync(index, "r");
        try {
            const size = fs.fstatSync(fd).size;
            const data = Buffer.alloc(Math.min(size, 512_000));
            const bytes = fs.readSync(fd, data, 0, data.length, size - data.length);
            const lines = data.toString("utf8", 0, bytes).split(/\r?\n/);
            for (let i = lines.length - 1; i >= 0; --i) {
                try {
                    const row = JSON.parse(lines[i]);
                    if (row.id === id && typeof row.thread_name === "string")
                        return row.thread_name.trim().slice(0, 120);
                } catch {}
            }
        } finally { fs.closeSync(fd); }
    } catch {}
    return "";
}

function harnessProcess(client) {
    if (process.platform !== "win32") return 0;
    const expected = client === "Codex" ? "codex.exe" : client === "Cursor" ? "Cursor.exe" : "claude.exe";
    const script = `$current = ${process.ppid}
        for ($i = 0; $i -lt 6 -and $current -gt 0; $i++) {
            $process = Get-CimInstance Win32_Process -Filter "ProcessId = $current"
            if (!$process) { break }
            if ($process.Name -eq '${expected}') { $current; break }
            $current = $process.ParentProcessId
        }`;
    const shell = path.join(process.env.SystemRoot || "C:\\Windows", "System32", "WindowsPowerShell", "v1.0", "powershell.exe");
    const result = spawnSync(shell, ["-NoProfile", "-NonInteractive", "-Command", script], {
        encoding: "utf8", windowsHide: true, timeout: 1500, maxBuffer: 4096,
    });
    return result.status === 0 ? Number(result.stdout.trim()) || 0 : 0;
}

function codexStatus(event, state, previous) {
    const now = Date.now();
    const newTurn = event.hook_event_name === "UserPromptSubmit" || previous.state === "done" && state !== "done";
    const started = !newTurn && Number.isSafeInteger(previous.started) ? previous.started : now;
    const title = !newTurn && previous.title && state !== "done" ? previous.title
        : codexTitle(event.session_id) || previous.title || "";
    const lastMessage = event.hook_event_name === "Stop" ? event.last_assistant_message : null;
    let activity;
    if (state === "working") {
        switch (event.hook_event_name) {
        case "UserPromptSubmit": activity = "Reading request"; break;
        case "PreToolUse": activity = toolActivity(event.tool_name); break;
        case "PostToolUse":
        case "PostToolUseFailure": activity = "Reviewing results"; break;
        }
    }
    const transcript = typeof event.transcript_path === "string" ? event.transcript_path.slice(0, 1024)
        : previous.transcript;
    return { title, started, activity, transcript, ...(state === "done" || state === "interrupted" ||
        state === "error" || state === "usage_limit" ? {
        finished: now, preview: typeof lastMessage === "string" ? lastMessage.trim().slice(0, 720) : "",
    } : {}) };
}

// Only a synchronous PermissionRequest can return a decision. Never wait on
// status hooks, or turn a missing/late reply into permission.
function requestDecision(client, event, fallback) {
    try {
        const { folder } = require("./status.cjs");
        if (!folder || !event.tool_name || event.tool_input == null) return;
        const name = fs.readFileSync(path.join(folder, "permissions.pipe"), "utf8");
        if (!/^WinLook-[a-f0-9]{32}$/.test(name)) return;
        const detail = String(event.tool_name) + "\n" + JSON.stringify(event.tool_input);
        if (detail.length > 2000) return;
        const socket = require("node:net").createConnection("\\\\.\\pipe\\" + name);
        const timeout = setTimeout(() => socket.destroy(), 15000);
        socket.once("error", () => socket.destroy());
        let decided = false;
        socket.once("close", () => {
            clearTimeout(timeout);
            if (!decided) fallback();
        });
        socket.once("connect", () => socket.write(JSON.stringify({
            client, detail, project: path.basename(event.cwd || "").slice(0, 100)
        }) + "\n"));
        let reply = "";
        socket.setEncoding("utf8");
        socket.on("data", chunk => {
            reply += chunk;
            if (!reply.includes("\n")) return;
            socket.destroy();
            if (reply !== "once\n" && reply !== "reject\n") return;
            decided = true;
            const decision = reply === "once\n" ? { behavior: "allow" }
                : { behavior: "deny", message: "Declined in WinLook" };
            process.stdout.write(JSON.stringify({ hookSpecificOutput: {
                hookEventName: "PermissionRequest", decision
            } }) + "\n");
        });
        return true;
    } catch { /* Keep the client's normal permission prompt. */ }
}

// Cursor blocks a tool when a permission hook returns JSON that does not match
// its schema. Status hooks answer immediately and never decide a permission.
function cursorOutput(name) {
    if (name === "beforeSubmitPrompt") return "{\"continue\":true}\n";
    if (["preToolUse", "beforeShellExecution", "beforeMCPExecution", "beforeReadFile"].includes(name))
        return "{\"permission\":\"allow\"}\n";
    return "{}\n";
}

function reportCursor(event) {
    const name = ({
        UserPromptSubmit: "beforeSubmitPrompt",
        Stop: "stop",
        AgentResponse: "afterAgentResponse",
        AgentThought: "afterAgentThought",
        SessionStart: "sessionStart",
        SessionEnd: "sessionEnd",
    })[event.hook_event_name] ?? event.hook_event_name;
    if (name === "sessionStart") {
        connected("Cursor");
        return;
    }
    const session = typeof event.conversation_id === "string" && event.conversation_id
        ? event.conversation_id : typeof event.session_id === "string" ? event.session_id : "";
    if (!session) return;
    const previous = previousStatus("Cursor", session);
    const project = typeof event.cwd === "string" && event.cwd ? event.cwd
        : Array.isArray(event.workspace_roots) && typeof event.workspace_roots[0] === "string"
            ? event.workspace_roots[0] : "";
    let state;
    if (name === "sessionEnd") {
        const last = previous.state;
        if (["done", "error", "interrupted", "usage_limit"].includes(last)) return;
        const active = last === "working" || last === "approval" || last === "question";
        state = event.reason === "error" && active ? "error" : active ? "interrupted" : "closed";
    } else if (name === "stop") {
        state = event.status === "aborted" ? "interrupted" : event.status === "error" ? "error" : "done";
    } else if (["beforeSubmitPrompt", "preToolUse", "postToolUse", "postToolUseFailure", "afterAgentThought",
        "afterAgentResponse", "beforeShellExecution", "afterShellExecution", "beforeReadFile", "afterFileEdit",
        "beforeMCPExecution", "afterMCPExecution"].includes(name)) {
        state = "working";
    } else return;
    if (state === "closed") {
        publish("Cursor", session, project, state);
        return;
    }
    const now = Date.now();
    const newTurn = name === "beforeSubmitPrompt" ||
        (state === "working" && ["done", "interrupted", "error", "usage_limit"].includes(previous.state));
    const started = !newTurn && Number.isSafeInteger(previous.started) ? previous.started : now;
    const promptTitle = String(event.prompt ?? "").split(/\r?\n/).map(line => line.trim()).find(Boolean) ?? "";
    const title = previous.title || promptTitle.replace(/\s+/g, " ").slice(0, 120);
    let activity;
    if (state === "working") {
        if (name === "beforeSubmitPrompt") activity = "Reading request";
        else if (name === "afterAgentThought") activity = "Thinking";
        else if (["postToolUse", "postToolUseFailure", "afterShellExecution", "afterMCPExecution", "afterFileEdit"].includes(name))
            activity = "Reviewing results";
        else if (name === "beforeShellExecution") activity = "Running a command";
        else if (name === "beforeReadFile") activity = "Reading files";
        else if (name === "afterAgentResponse") activity = previous.activity;
        else activity = toolActivity(String(event.tool_name ?? "").split(":").pop());
    }
    const reply = typeof event.text === "string" ? event.text.trim().slice(0, 720) : "";
    const preview = reply || (typeof previous.preview === "string" ? previous.preview : "");
    const terminal = state === "done" || state === "interrupted" || state === "error";
    const processId = Number(previous.processId) || (state === "working" ? harnessProcess("Cursor") : 0);
    publish("Cursor", session, project, state, {
        title, started, ...(activity ? { activity } : {}),
        ...(processId ? { processId } : {}),
        ...(terminal ? { finished: now, preview } : reply ? { preview: reply } : {}),
    });
}

let input = "";
process.stdin.setEncoding("utf8");
process.stdin.on("data", chunk => {
    if (input.length + chunk.length > 512_000) process.exit(0);
    input += chunk;
});
process.stdin.on("end", () => {
    try {
        const event = JSON.parse(input);
        if (process.argv[2] === "cursor") {
            try { reportCursor(event); } catch { /* Status never blocks Cursor. */ }
            const name = ({
                UserPromptSubmit: "beforeSubmitPrompt", Stop: "stop", AgentResponse: "afterAgentResponse",
                AgentThought: "afterAgentThought",
            })[event.hook_event_name] ?? event.hook_event_name;
            process.stdout.write(cursorOutput(name));
            return;
        }
        const client = process.argv[2] === "codex" ? "Codex"
            : process.argv[2] === "claude" ? "Claude Code" : null;
        const tool = String(event.tool_name ?? "").toLowerCase();
        const isQuestion = client === "Claude Code" && tool === "askuserquestion";
        const name = event.hook_event_name;
        if (client && name === "SessionStart") connected(client);
        let state;
        if (name === "SessionEnd") {
            // Preserve terminal status; if the session exits without Stop, stop showing it as working.
            const last = client === "Codex" ? previousStatus(client, event.session_id).state : "";
            if (["done", "error", "interrupted", "usage_limit"].includes(last)) return;
            state = last === "working" || last === "approval" || last === "question" ? "interrupted" : "closed";
        } else if (name === "Stop") state = client === "Codex" && event.error ? terminalError(event.error) : "done";
        else if (name === "Interrupt") state = "interrupted";
        else if (name === "PermissionRequest" || (name === "Notification" && event.notification_type === "permission_prompt"))
            state = isQuestion ? "question" : "approval";
        else if (name === "PreToolUse" && isQuestion) state = "question";
        else if (["UserPromptSubmit", "PreToolUse", "PostToolUse", "PostToolUseFailure"].includes(name))
            state = "working";
        if (client && state === "closed") publish(client, event.session_id, event.cwd, state);
        else if (client && state) {
            const previous = previousStatus(client, event.session_id);
            const details = client === "Codex" ? codexStatus(event, state, previous) : {};
            // Codex also submits short-lived background prompts with only a cwd.
            // Wait for chat identity, tool use or an actual request for attention.
            if (client === "Codex" && !previous.state && !details.title && !details.transcript &&
                (name === "UserPromptSubmit" || state === "interrupted" || state === "done")) {
                connected(client);
                return;
            }
            const processId = previous.processId ?? (state === "working" ? harnessProcess(client) : undefined);
            const report = () => publish(client, event.session_id, event.cwd, state, {
                ...details,
                processId, windowsTerminal: Boolean(process.env.WT_SESSION),
            });
            if (name !== "PermissionRequest" || isQuestion || !requestDecision(client, event, report)) report();
        }
    } catch {
        // Status hooks never block the original client.
    }
});
