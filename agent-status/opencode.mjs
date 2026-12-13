import fs from "node:fs";
import path from "node:path";
import { randomBytes } from "node:crypto";
import status from "./status.cjs";

export async function WinLookAgentStatus({ client, directory }) {
    if (!status.folder) return {};
    status.connected("OpenCode");
    const replies = path.join(status.folder, "replies");
    const sessions = new Map();
    const pending = new Map();
    const latest = id => [...pending.values()].find(request => request.session === id);
    const write = id => {
        const request = latest(id);
        const { state = "closed", ...activity } = sessions.get(id) ?? {};
        status.publish("OpenCode", id, directory, request?.state ?? state, {
            ...activity, processId: process.pid, windowsTerminal: Boolean(process.env.WT_SESSION),
            ...(request ? { token: request.token, detail: request.detail,
                alwaysScope: request.alwaysScope, questions: request.questions, replyFailed: request.replyFailed } : {}),
        });
    };

    async function loadTitle(id, session) {
        try {
            const result = await client.session?.get?.({ path: { id }, query: { directory } });
            if (sessions.get(id) !== session || session.title || typeof result?.data?.title !== "string") return;
            session.title = result.data.title.trim().slice(0, 120);
            write(id);
        } catch {
            // Status is still available when OpenCode cannot provide the title.
        }
    }

    async function loadPreview(id, session) {
        try {
            const result = await client.session?.messages?.({ path: { id }, query: { directory, limit: 1 } });
            if (sessions.get(id) !== session || session.state !== "done") return;
            const message = result?.data?.[0];
            if (message?.info?.role !== "assistant" || message.info.time?.created < session.started ||
                !Number.isFinite(message.info.time?.created)) return;
            if (message.info.error) {
                session.state = status.terminalError(message.info.error);
            } else {
                session.preview = (message.parts ?? []).filter(part => part.type === "text" &&
                    !part.synthetic && !part.ignored && typeof part.text === "string")
                    .map(part => part.text.trim().slice(0, 720)).filter(Boolean).join("\n").slice(0, 720);
                if (!session.preview) return;
            }
            write(id);
        } catch {
            // Keep the finished status when no reply is available.
        }
    }

    function receive(file) {
        if (typeof file !== "string" || !/^[a-f0-9]{32}\.json$/.test(file)) return;
        const request = [...pending.values()].find(item => item.token && file === item.token + ".json");
        const target = path.join(replies, file);
        if (!request) return;
        if (request.inFlight) return;
        let command;
        try {
            const fd = fs.openSync(target, "r");
            let identity;
            try {
                const fileStat = fs.fstatSync(fd, { bigint: true });
                if (fileStat.size > 20000n) return;
                identity = [fileStat.ino, fileStat.birthtimeNs, fileStat.mtimeNs, fileStat.size].join(":");
                if (identity === request.consumedFile) return;
                command = JSON.parse(fs.readFileSync(fd, "utf8"));
            } finally { fs.closeSync(fd); }
            if (command?.token !== request.token) return;
            request.consumedFile = identity;
            request.inFlight = true;
        } catch {
            request.inFlight = false;
            return;
        }
        void send(request, command, target);
    }

    async function send(request, command, target) {
        try {
            let result;
            if (request.state === "approval") {
                if (!["once", "reject"].includes(command.decision) &&
                    !(command.decision === "always" && request.alwaysScope)) throw new Error();
                if (client.permission?.reply) {
                    result = await client.permission.reply({ requestID: request.id, directory, reply: command.decision });
                } else if (client.postSessionIdPermissionsPermissionId) {
                    result = await client.postSessionIdPermissionsPermissionId({
                        path: { id: request.session, permissionID: request.id },
                        query: { directory }, body: { response: command.decision } });
                } else {
                    result = await client._client.post({
                        url: "/permission/{requestID}/reply", path: { requestID: request.id },
                        query: { directory }, body: { reply: command.decision },
                        headers: { "Content-Type": "application/json" } });
                }
            } else {
                const answers = command.answers;
                if (command.decision !== "answer" || !Array.isArray(answers) ||
                    answers.length !== request.questions.length || !answers.every((row, i) =>
                        Array.isArray(row) && row.length > 0 &&
                        row.length <= (request.questions[i].multiple ? request.questions[i].options.length + 1 : 1) &&
                        new Set(row).size === row.length && row.every(answer =>
                            typeof answer === "string" && answer.trim().length > 0 && answer.length <= 1000) &&
                        row.filter(answer => !request.questions[i].options.includes(answer)).length <=
                            (request.questions[i].custom ? 1 : 0)))
                    throw new Error();
                result = await client._client.post({
                    url: "/question/{requestID}/reply", path: { requestID: request.id },
                    query: { directory }, body: { answers }, headers: { "Content-Type": "application/json" } });
            }
            if (result?.error || result?.data === false || result?.response?.ok === false) throw new Error();
            if (pending.get(request.id) === request) pending.delete(request.id);
        } catch {
            request.replyFailed = true;
        } finally {
            try { fs.rmSync(target, { force: true }); } catch {}
            request.inFlight = false;
            updateReplyPoll();
            write(request.session);
        }
    }

    let replyPoll;
    function updateReplyPoll() {
        const live = [...pending.values()].some(request => request.token);
        if (!live) {
            clearInterval(replyPoll);
            replyPoll = undefined;
        } else if (!replyPoll) {
            // WinLook publishes via an atomic rename; Windows directory notifications may miss it.
            // Poll only known live tokens, never scan or replay files from interrupted sessions.
            replyPoll = setInterval(() => {
                for (const request of pending.values())
                    if (request.token) receive(request.token + ".json");
            }, 150);
            replyPoll.unref();
        }
    }

    function replyDirectoryReady() {
        try { return fs.statSync(replies).isDirectory(); } catch { return false; }
    }

    return {
        event: async ({ event }) => {
            const data = event.properties ?? {};
            const id = data.sessionID ?? data.info?.id;
            if (typeof id !== "string" || !id) return;
            const session = sessions.get(id);
            switch (event.type) {
            case "session.status":
                if (data.status?.type === "busy" || data.status?.type === "retry") {
                    if (session?.state === "working") return;
                    const turn = { state: "working", started: Date.now(), title: session?.title ?? "" };
                    sessions.set(id, turn);
                    write(id);
                    if (!turn.title) void loadTitle(id, turn);
                    return;
                }
                if (data.status?.type !== "idle") return;
                // OpenCode can send both the idle status and the idle event for the same turn.
            case "session.idle":
                if (session?.state !== "working") return;
                session.state = "done";
                session.finished = Date.now();
                void loadPreview(id, session);
                break;
            case "session.updated":
                if (!session || typeof data.info?.title !== "string") return;
                {
                    const title = data.info.title.trim().slice(0, 120);
                    if (title === session.title) return;
                    session.title = title;
                }
                break;
            case "session.error": {
                for (const [requestId, request] of pending)
                    if (request.session === id) pending.delete(requestId);
                const state = status.terminalError(data.error);
                const finished = state === session?.state && session.finished ? session.finished : Date.now();
                sessions.set(id, { title: session?.title, started: session?.started, finished, state });
                break;
            }
            case "session.deleted":
                sessions.delete(id);
                for (const [requestId, request] of pending)
                    if (request.session === id) pending.delete(requestId);
                break;
            case "permission.asked":
            case "permission.updated":
            case "question.asked": {
                if (typeof data.id !== "string" || !data.id) return;
                const question = event.type === "question.asked";
                const request = { id: data.id, session: id, state: question ? "question" : "approval" };
                if (question && Array.isArray(data.questions) && data.questions.length > 0 &&
                    data.questions.length <= 5 && data.questions.every(item =>
                        typeof item.question === "string" && item.question.length <= 600 &&
                        Array.isArray(item.options) && item.options.length <= 12 &&
                        item.options.every(option => typeof option.label === "string" && option.label.length <= 150)
                        && (item.custom !== false || item.options.length > 0)) && client._client?.post) {
                    request.questions = data.questions.map(item => ({ question: item.question,
                        multiple: item.multiple === true, custom: item.custom !== false,
                        options: item.options.map(option => option.label) }));
                } else if (!question && typeof data.permission === "string" &&
                           Array.isArray(data.patterns) && data.patterns.length && data.patterns.every(pattern => typeof pattern === "string")) {
                    const command = data.metadata?.command;
                    const detail = [data.permission, ...data.patterns, typeof command === "string" ? command : ""]
                        .filter(Boolean).join("\n");
                    if (detail.length <= 2000) {
                        request.detail = detail;
                        if (Array.isArray(data.always) && data.always.length &&
                            data.always.every(pattern => typeof pattern === "string" && pattern.trim()) &&
                            data.always.join("\n").length <= 1000)
                            request.alwaysScope = data.always.join("\n");
                    }
                }
                const previous = pending.get(request.id);
                if (previous?.session === request.session && previous.state === request.state &&
                    previous.detail === request.detail && previous.alwaysScope === request.alwaysScope &&
                    JSON.stringify(previous.questions) === JSON.stringify(request.questions) && previous.token) {
                    break;
                }
                const canRespond = client.permission?.reply || client.postSessionIdPermissionsPermissionId || client._client?.post;
                if (((request.detail && canRespond) || request.questions) && replyDirectoryReady()) {
                    request.token = randomBytes(16).toString("hex");
                }
                pending.set(data.id, request);
                break;
            }
            case "permission.replied":
            case "question.replied":
            case "question.rejected":
                pending.delete(data.requestID ?? data.permissionID);
                break;
            default:
                return;
            }
            updateReplyPoll();
            write(id);
        },
    };
}

export default { id: "winlook-agent-status", server: WinLookAgentStatus };
