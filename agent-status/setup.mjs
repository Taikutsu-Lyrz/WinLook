import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { randomUUID } from "node:crypto";
import { spawnSync } from "node:child_process";
import { fileURLToPath, pathToFileURL } from "node:url";
import status from "./status.cjs";

const adapter = path.dirname(fileURLToPath(import.meta.url));
const [mode, clients, profile = "auto"] = process.argv.slice(2);
const selected = [...new Set((clients ?? "").split(","))];
const home = os.homedir();

function readConfig(file, jsonc = false) {
    if (!fs.existsSync(file)) return {};
    let text = fs.readFileSync(file, "utf8").replace(/^\uFEFF/, "");
    if (jsonc) {
        const tokens = /"(?:\\[\s\S]|[^"\\])*"|\/\/[^\r\n]*|\/\*[\s\S]*?\*\//g;
        text = text.replace(tokens, token => token.startsWith('"') ? token : " ")
            .replace(/"(?:\\[\s\S]|[^"\\])*"|,(?=\s*[\]}])/g, token => token === "," ? "" : token);
    }
    const value = JSON.parse(text);
    if (!value || typeof value !== "object" || Array.isArray(value)) throw new Error("Expected a JSON object.");
    return value;
}

function replace(file, contents) {
    fs.mkdirSync(path.dirname(file), { recursive: true });
    const before = fs.existsSync(file) ? fs.readFileSync(file) : null;
    if (before?.equals(Buffer.from(contents))) return;
    const stamp = randomUUID();
    if (before) fs.writeFileSync(file + ".winlook-" + stamp + ".bak", before, { flag: "wx" });
    const temp = file + "." + stamp + ".tmp";
    try {
        fs.writeFileSync(temp, contents, { flag: "wx" });
        fs.renameSync(temp, file);
    } finally { fs.rmSync(temp, { force: true }); }
}

function hookSetup(client) {
    const codex = client === "codex";
    const file = codex ? path.join(process.env.CODEX_HOME || path.join(home, ".codex"), "hooks.json")
        : path.join(process.env.CLAUDE_CONFIG_DIR || path.join(home, ".claude"), "settings.json");
    const hookFile = path.join(adapter, "hook.cjs");
    const legacyCommand = '"' + process.execPath + '" "' + hookFile + '" ' + client;
    const quotePowerShell = value => "'" + value.replaceAll("'", "''") + "'";
    const command = "& " + quotePowerShell(process.execPath) + " " + quotePowerShell(hookFile) + " " + client;
    const handler = codex ? { type: "command", command }
        : { type: "command", command: process.execPath, args: [hookFile, client] };
    const events = ["SessionStart", "UserPromptSubmit", "PreToolUse", "PostToolUse", "PermissionRequest", "Stop", "SessionEnd",
        ...(codex ? ["Interrupt"] : ["Notification", "PostToolUseFailure"])];
    const hasHook = groups => Array.isArray(groups) &&
        groups.some(group => Array.isArray(group?.hooks) && group.hooks.some(hook =>
            hook?.type === "command" && hook.command === handler.command &&
            JSON.stringify(hook.args) === JSON.stringify(handler.args)));
    const config = readConfig(file);
    if (mode === "connect") {
        if (config.hooks != null && (typeof config.hooks !== "object" || Array.isArray(config.hooks)))
            throw new Error("The existing hooks configuration has an unexpected format.");
        config.hooks ??= {};
        let changed = false;
        for (const event of events) {
            config.hooks[event] ??= [];
            if (!Array.isArray(config.hooks[event])) throw new Error("The existing " + event + " hooks need a manual merge.");
            if (!hasHook(config.hooks[event])) {
                const old = config.hooks[event]
                    .find(group => Array.isArray(group?.hooks) &&
                        group.hooks.some(hook => hook?.type === "command" && hook.command === legacyCommand));
                if (old) {
                    const index = old.hooks.findIndex(hook => hook?.type === "command" && hook.command === legacyCommand);
                    old.hooks[index] = { ...old.hooks[index], ...handler };
                } else {
                    config.hooks[event].push({ hooks: [handler] });
                }
                changed = true;
            }
        }
        if (changed) replace(file, JSON.stringify(config, null, 2) + "\n");
    }
    const saved = readConfig(file);
    if (!events.every(event => hasHook(saved.hooks?.[event]))) {
        if (codex) throw new Error("Use Connect selected to install the current WinLook hooks in " + file);
        throw new Error("The WinLook hooks are missing from " + file);
    }
    return codex ? "Hooks saved. In Codex, open Settings → Hooks (or run /hooks in the Codex CLI) and review the WinLook hooks. Then start a new chat."
        : "Hooks saved. Restart Claude Code and open a session.";
}

function openCodeSetup() {
    const root = process.env.OPENCODE_CONFIG_DIR || path.join(process.env.XDG_CONFIG_HOME || path.join(home, ".config"), "opencode");
    const configPath = process.env.OPENCODE_CONFIG || path.join(root, "opencode.json");
    const jsonc = !process.env.OPENCODE_CONFIG && path.join(root, "opencode.jsonc");
    const readPath = jsonc && fs.existsSync(jsonc) ? jsonc : configPath;
    const url = pathToFileURL(path.join(adapter, "opencode.mjs")).href;
    const wrapper = 'export { WinLookAgentStatus } from ' + JSON.stringify(url) + ';\n';
    const pluginPath = path.join(root, "plugins", "winlook-agent-status.js");
    // OpenCode 1.x loads loose plugins from the global plugins directory, including
    // when the user's config is JSONC. New directory-based configs use "plugins".
    const existing = readConfig(readPath, true);
    const modern = Object.hasOwn(existing, "plugins");
    if (modern) {
        if (!Array.isArray(existing.plugins)) throw new Error("The existing plugins list needs a manual merge.");
        const directoryUrl = pathToFileURL(adapter + path.sep).href;
        const present = entries => entries.some(entry => entry === directoryUrl ||
            entry === directoryUrl.slice(0, -1) || entry === adapter);
        if (present(existing.plugins)) return "Plugin verified. Restart OpenCode.";
        if (readPath !== configPath || path.extname(configPath).toLowerCase() === ".jsonc")
            throw new Error("Add the adapter folder to the existing plugins list in " + readPath);
        if (mode === "connect" && !existing.plugins.includes(directoryUrl)) {
            readConfig(configPath);
            existing.plugins.push(directoryUrl);
            replace(configPath, JSON.stringify(existing, null, 2) + "\n");
        }
        if (!readConfig(configPath).plugins?.includes(directoryUrl)) throw new Error("The adapter is missing from " + configPath);
    } else {
        if (mode === "connect") {
            if (fs.existsSync(pluginPath) && fs.readFileSync(pluginPath, "utf8") !== wrapper)
                throw new Error("A different plugin already uses " + pluginPath);
            // An earlier manual install of the same adapter is already enough.
            if (!existing?.plugin?.includes?.(url)) replace(pluginPath, wrapper);
        }
        if ((!fs.existsSync(pluginPath) || fs.readFileSync(pluginPath, "utf8") !== wrapper) && !existing?.plugin?.includes?.(url))
            throw new Error("The WinLook adapter is missing from " + root);
    }
    return "Plugin configured. Restart OpenCode and open a session.";
}

function cursorSetup() {
    const root = process.env.CURSOR_CONFIG_DIR || path.join(home, ".cursor");
    const file = path.join(root, "hooks.json");
    const hookFile = path.join(adapter, "hook.cjs");
    if (hookFile.includes('"'))
        throw new Error("The Cursor hook command cannot be quoted safely.");
    // Cursor passes the command through another shell on Windows, which strips
    // nested quotes. Keep a single quoted argument and an unquoted Node.js path.
    let node = process.execPath;
    if (/\s/.test(node)) {
        const short = spawnSync(path.join(process.env.SystemRoot || "C:\\Windows", "System32", "cmd.exe"),
            ["/d", "/c", "for %I in (\"" + node + "\") do @echo %~sI"],
            { encoding: "utf8", windowsHide: true, timeout: 5000, windowsVerbatimArguments: true });
        node = short.status === 0 ? short.stdout.trim() : "";
        if (!node || /\s/.test(node) || !fs.existsSync(node)) node = "node";
    }
    const command = node + ' "' + hookFile + '" cursor';
    const events = ["sessionStart", "sessionEnd", "beforeSubmitPrompt", "preToolUse", "postToolUse",
        "postToolUseFailure", "afterAgentThought", "afterAgentResponse", "stop"];
    const ours = hook => typeof hook?.command === "string" &&
        hook.command.toLowerCase().includes(hookFile.toLowerCase()) &&
        /(?:^|\s)cursor"?$/.test(hook.command.trim());
    const config = fs.existsSync(file) ? readConfig(file) : { version: 1, hooks: {} };
    if (config.version != null && typeof config.version !== "number")
        throw new Error("The existing Cursor hooks file has an unexpected version.");
    config.version ??= 1;
    if (mode === "connect") {
        if (config.hooks != null && (typeof config.hooks !== "object" || Array.isArray(config.hooks)))
            throw new Error("The existing Cursor hooks configuration has an unexpected format.");
        config.hooks ??= {};
        let changed = false;
        for (const event of events) {
            config.hooks[event] ??= [];
            if (!Array.isArray(config.hooks[event]))
                throw new Error("The existing " + event + " hooks need a manual merge.");
            const index = config.hooks[event].findIndex(ours);
            if (index >= 0) {
                if (config.hooks[event][index].command !== command) {
                    config.hooks[event][index] = { ...config.hooks[event][index], command };
                    changed = true;
                }
            } else {
                config.hooks[event].push({ command });
                changed = true;
            }
        }
        if (changed) replace(file, JSON.stringify(config, null, 2) + "\n");
    }
    const saved = readConfig(file);
    if (!events.every(event => Array.isArray(saved.hooks?.[event]) && saved.hooks[event].some(ours)))
        throw new Error("The WinLook Cursor hooks are missing from " + file);
    return "Hooks saved. Cursor reloads them automatically. Open an agent chat to send a signal.";
}

function deepSeekSetup() {
    if (!/^[a-zA-Z0-9_-]{1,48}$/.test(profile)) throw new Error("Enter a valid DeepSeek profile name.");
    const profiles = path.join(process.env.DSH_HOME || path.join(home, ".dsh"), "profiles");
    const manifest = name => path.join(profiles, name, "package.json");
    const selectedProfile = profile === "auto" ? (fs.existsSync(manifest("desktop")) ? "desktop" : "web") : profile;
    const file = manifest(selectedProfile);
    const installed = () => readConfig(file).dsh?.profile?.bundles?.includes?.("winlook-agent-status");
    if (mode === "connect" && !installed()) {
        const bundledCli = [process.env.LOCALAPPDATA && path.join(process.env.LOCALAPPDATA, "Programs"), process.env.ProgramFiles]
            .filter(Boolean).map(root => path.join(root, "DeepSeek Harness", "resources", "runtime", "cli", "bin", "dsh.cmd"))
            .find(file => fs.existsSync(file));
        const script = "$ErrorActionPreference='Stop'; $cli=$env:WINLOOK_DSH_CLI; " +
            "if (!$cli) { $cli=(Get-Command dsh -ErrorAction Stop).Source }; " +
            "& $cli plugin --profile $env:WINLOOK_DSH_PROFILE add $env:WINLOOK_DSH_BUNDLE; exit $LASTEXITCODE";
        const result = spawnSync("powershell.exe", ["-NoProfile", "-NonInteractive", "-EncodedCommand",
            Buffer.from(script, "utf16le").toString("base64")], {
            env: { ...process.env, WINLOOK_DSH_CLI: bundledCli ?? "", WINLOOK_DSH_PROFILE: selectedProfile,
                WINLOOK_DSH_BUNDLE: "link:" + adapter.replace(/\\/g, "/") },
            windowsHide: true, timeout: 75000, encoding: "utf8", maxBuffer: 1024 * 1024,
        });
        if (result.status !== 0) throw new Error("DeepSeek Harness couldn’t add the bundle. Check that dsh and pnpm are available.");
    }
    if (!installed()) throw new Error("The WinLook bundle is missing from DeepSeek profile " + selectedProfile + ".");
    return "Bundle configured for DeepSeek profile " + selectedProfile + ". Waiting for a live signal.";
}

const setups = { codex: hookSetup, claude: hookSetup, opencode: openCodeSetup, cursor: cursorSetup, deepseek: deepSeekSetup };
if (!["connect", "verify"].includes(mode) || !selected.every(client => Object.hasOwn(setups, client))) {
    process.stderr.write("Use setup.mjs connect|verify codex,claude,opencode,cursor,deepseek [DeepSeek profile]\n");
    process.exitCode = 2;
} else {
    const results = selected.map(client => {
        try {
            const message = setups[client](client);
            const seen = status.folder && path.join(status.folder, client + ".connected");
            const lastSeen = seen && fs.existsSync(seen) ? fs.statSync(seen).mtime.toISOString() : null;
            return { client, ok: true, message, lastSeen };
        } catch (error) {
            const message = error instanceof SyntaxError ? "Existing configuration could not be parsed safely. Use the manual instructions."
                : error.message;
            return { client, ok: false, message };
        }
    });
    process.stdout.write(JSON.stringify(results));
    if (results.some(result => !result.ok)) process.exitCode = 1;
}
