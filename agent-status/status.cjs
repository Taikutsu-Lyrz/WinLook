const fs = require("node:fs");
const path = require("node:path");
const crypto = require("node:crypto");

const folder = process.env.LOCALAPPDATA && path.join(process.env.LOCALAPPDATA, "WinLook", "AgentStatus");
const sessionKey = (client, session) => crypto.createHash("sha256").update(client + "\0" + session).digest("hex");
const clientIds = new Map([["Codex", "codex"], ["Claude Code", "claude"],
    ["OpenCode", "opencode"], ["DeepSeek Harness", "deepseek"]]);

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

module.exports = { folder, publish, connected, sessionKey, previousStatus, toolActivity };
