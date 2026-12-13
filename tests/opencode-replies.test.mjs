import assert from "node:assert/strict";
import fs from "node:fs";
import os from "node:os";
import path from "node:path";
import { setTimeout as sleep } from "node:timers/promises";

const root = fs.mkdtempSync(path.join(os.tmpdir(), "winlook-opencode-test-"));
process.env.LOCALAPPDATA = root;
try {
    const { default: status } = await import("../agent-status/status.cjs");
    const { WinLookAgentStatus } = await import("../agent-status/opencode.mjs");
    const replies = path.join(status.folder, "replies");
    fs.mkdirSync(replies, { recursive: true });
    const calls = [];
    const plugin = await WinLookAgentStatus({
        directory: root,
        client: { permission: { reply: async args => { calls.push(args); return { data: true }; } } },
    });
    const sessionID = "fixture";
    const act = (type, properties) => plugin.event({ event: { type, properties: { sessionID, ...properties } } });
    const state = () => status.previousStatus("OpenCode", sessionID);
    const ask = (id, type = "permission.asked") => act(type, { id, permission: "fixture", patterns: ["fixture-only"] });
    const put = (token, decision) => {
        const target = path.join(replies, token + ".json");
        const temp = target + ".tmp";
        fs.writeFileSync(temp, JSON.stringify({ token, decision }));
        fs.renameSync(temp, target);
        return target;
    };
    const until = async (condition) => {
        for (let i = 0; i < 40; i++) {
            if (condition()) return;
            await sleep(50);
        }
        assert.fail("Timed out waiting for the simulated reply");
    };

    await act("session.status", { status: { type: "busy" } });
    await ask("test-deny");
    const token = state().token;
    assert.match(token, /^[a-f0-9]{32}$/);
    const old = put(token, "reject");
    await ask("test-deny", "permission.updated");
    assert.equal(state().token, token, "a duplicate event must not invalidate the queued decision");
    await until(() => calls.length === 1 && !fs.existsSync(old));
    assert.deepEqual(calls[0], { requestID: "test-deny", directory: root, reply: "reject" });

    await ask("test-allow");
    const newToken = state().token;
    assert.notEqual(newToken, token);
    const orphan = put(token, "reject");
    const approved = put(newToken, "once");
    await until(() => calls.length === 2 && !fs.existsSync(approved));
    assert.deepEqual(calls[1], { requestID: "test-allow", directory: root, reply: "once" });
    assert.ok(fs.existsSync(orphan), "expired decisions are not replayed");

    await ask("test-interrupt");
    const interrupted = put(state().token, "once");
    await act("session.error", { error: { name: "MessageAbortedError" } });
    await sleep(350);
    assert.equal(calls.length, 2, "an interrupted request cannot approve anything");
    assert.ok(fs.existsSync(interrupted));
    assert.equal(state().state, "interrupted");
    console.log("OpenCode fixture: atomic replies, duplicate events, stale tokens and interruption passed.");
} finally {
    fs.rmSync(root, { recursive: true, force: true });
}
