const fs = require("node:fs");
const path = require("node:path");
const crypto = require("node:crypto");

const folder = process.env.LOCALAPPDATA && path.join(process.env.LOCALAPPDATA, "WinLook", "AgentStatus");
const sessionKey = (client, session) => crypto.createHash("sha256").update(client + "\0" + session).digest("hex");
const clientIds = new Map([["Codex", "codex"], ["Claude Code", "claude"],
    ["OpenCode", "opencode"], ["Cursor", "cursor"], ["DeepSeek Harness", "deepseek"]]);

function connected(client) {
    const id = clientIds.get(client);
    if (!folder || !id) return;
    const file = path.join(folder, id + ".connected");
    try {
        if (!fs.existsSync(file) || Date.now() - fs.statSync(file).mtimeMs > 5000)
            fs.writeFileSync(file, "");
    } catch {}
}

function publish(client, session, cwd, state, pending = {}) {
    if (!folder || typeof session !== "string" || !session) return;
    connected(client);
    const dest = path.join(folder, sessionKey(client, session) + ".json");
    let temp;
    try {
        if (state === "closed") {
            fs.rmSync(dest, { force: true });
            return;
        }
        const project = typeof cwd === "string" ? cwd.split(/[\\/]/).filter(Boolean).pop()?.slice(0, 100) : "";
        temp = dest + "." + crypto.randomUUID() + ".tmp";
        fs.writeFileSync(temp, JSON.stringify({ client, project, state, ...pending }), { flag: "wx" });
        fs.renameSync(temp, dest);
    } catch {
        // The WinLook plugin may be disabled or Windows might briefly lock the file.
        if (temp) try { fs.rmSync(temp, { force: true }); } catch {}
    }
}

function previousStatus(client, session) {
    if (!folder || typeof session !== "string" || !session) return {};
    const file = path.join(folder, sessionKey(client, session) + ".json");
    try {
        if (fs.statSync(file).size <= 32768)
            return JSON.parse(fs.readFileSync(file, "utf8")) ?? {};
    } catch {}
    return {};
}

function toolActivity(name) {
    const tool = String(name ?? "").toLowerCase().replaceAll("-", "_").split("__").at(-1);
    if (/search|grep|find|glob|web_run/.test(tool)) return "Searching";
    if (/shell|bash|powershell|terminal|exec|write_stdin/.test(tool)) return "Running a command";
    if (/edit|patch|write/.test(tool)) return "Editing files";
    if (/read|view|list/.test(tool)) return "Reading files";
    if (/test/.test(tool)) return "Running tests";
    return "Using a tool";
}

// Only call this with structured error events, never tool output or assistant text.
function terminalError(error) {
    const items = [error, error?.data, error?.cause, error?.data?.error, error?.data?.cause];
    for (const value of items) {
        if (!value || typeof value !== "object") continue;
        const code = String(value.code ?? value.type ?? value.codex_error_info ?? "");
        const msg = typeof value.message === "string" ? value.message.slice(0, 2048) : "";
        if (/^(usage_limit_(?:exceeded|reached)|insufficient_quota|quota_exceeded|quota_exhausted|billing_hard_limit_reached)$/i.test(code) ||
            /(?:(?:hit|reached|exceeded) your usage limit|usage limit (?:has been )?(?:hit|reached|exceeded)|insufficient quota|exceeded your current quota|quota (?:is )?(?:exceeded|exhausted))/i.test(msg))
            return "usage_limit";
    }
    return items.some(value => value?.name === "MessageAbortedError") ? "interrupted" : "error";
}

module.exports = { folder, publish, connected, sessionKey, previousStatus, toolActivity, terminalError };
