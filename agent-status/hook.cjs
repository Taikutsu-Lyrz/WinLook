const fs = require("node:fs");
const os = require("node:os");
const path = require("node:path");
const { spawnSync } = require("node:child_process");
const { publish, connected, previousStatus, toolActivity } = require("./status.cjs");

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
    const expected = client === "Codex" ? "codex.exe" : "claude.exe";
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
    return { title, started, activity, ...(state === "done" || state === "interrupted" ? {
        finished: now, preview: typeof lastMessage === "string" ? lastMessage.trim().slice(0, 720) : "",
    } : {}) };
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
        const client = process.argv[2] === "codex" ? "Codex"
            : process.argv[2] === "claude" ? "Claude Code" : null;
        const tool = String(event.tool_name ?? "").toLowerCase();
        const isQuestion = client === "Claude Code" && tool === "askuserquestion";
        const name = event.hook_event_name;
        if (client && name === "SessionStart") connected(client);
        let state;
        if (name === "SessionEnd") {
            // Keep a completed Codex reply available for its normal preview lifetime.
            if (client === "Codex" && previousStatus(client, event.session_id).state === "done")
                return;
            state = "closed";
        } else if (name === "Stop") state = "done";
        else if (name === "Interrupt") state = "interrupted";
        else if (name === "PermissionRequest" || (name === "Notification" && event.notification_type === "permission_prompt"))
            state = isQuestion ? "question" : "approval";
        else if (name === "PreToolUse" && isQuestion) state = "question";
        else if (["UserPromptSubmit", "PreToolUse", "PostToolUse", "PostToolUseFailure"].includes(name))
            state = "working";
        if (client && state === "closed") publish(client, event.session_id, event.cwd, state);
        else if (client && state) {
            const previous = previousStatus(client, event.session_id);
            const processId = previous.processId ?? (state === "working" ? harnessProcess(client) : undefined);
            publish(client, event.session_id, event.cwd, state, {
                ...(client === "Codex" ? codexStatus(event, state, previous) : {}),
                processId, windowsTerminal: Boolean(process.env.WT_SESSION),
            });
        }
    } catch {
        // Status hooks never block the original client.
    }
});
