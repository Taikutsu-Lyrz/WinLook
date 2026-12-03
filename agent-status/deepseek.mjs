import status from "./status.cjs";

export const name = "winlook-agent-status";

function replyPreview(event) {
    const content = event.data?.message?.content;
    if (event.data?.interrupted || !Array.isArray(content) || content.some(block => block.type === "tool-call"))
        return "";
    let preview = "";
    for (const block of content) {
        if (block.type !== "text" || typeof block.text !== "string") continue;
        const text = block.text.trim();
        if (!text) continue;
        if (preview) preview += "\n";
        preview += text.slice(0, 720 - preview.length);
        if (preview.length >= 720) break;
    }
    return preview;
}

export function apply(ctx) {
    status.connected("DeepSeek Harness");
    const turns = new Map();
    const publish = (session, state, fields = {}) => status.publish("DeepSeek Harness", session.id, session.header.cwd,
        state, { processId: process.pid, windowsTerminal: Boolean(process.env.WT_SESSION), ...fields });
    const clock = event => Number.isSafeInteger(event.time) && event.time > 0 ? event.time : Date.now();
    const cleanTitle = value => typeof value === "string" ? value.trim().slice(0, 120) : "";
    const sessionTitle = session => cleanTitle(ctx.get?.("sessionTitle")?.get?.(session)?.title);
    const show = (session, turn) => {
        const calls = [...turn.tools.values()];
        const awaiting = calls.includes("ask_user_question");
        const activity = calls.length ? status.toolActivity(calls.at(-1)) : turn.activity;
        publish(session, awaiting ? "question" : "working", {
            title: turn.title, started: turn.started,
            activity: awaiting ? "" : turn.step > 1 ? `${activity} · Step ${turn.step}` : activity,
        });
    };
    function update(session, event, report = true) {
        const { type, data = {} } = event;
        let turn = turns.get(session.id);
        if (type === "turn/end") {
            turns.delete(session.id);
            const reason = data.reason?.kind;
            const state = reason === "failed" || reason === "error" || reason === "blocked" ? "error"
                : reason === "aborted" || reason === "cancelled" || reason === "interrupted" ? "interrupted" : "done";
            if (report) publish(session, state, {
                title: turn?.title ?? sessionTitle(session), started: turn?.started, finished: clock(event),
                preview: state === "done" ? turn?.preview : undefined,
            });
            return;
        }
        if (type === "turn/start" || (!turn && (type === "step/start" || type === "tool/call"))) {
            turn = { started: clock(event), title: sessionTitle(session), activity: "Starting turn",
                step: 0, preview: "", tools: new Map() };
            turns.set(session.id, turn);
        }
        if (!turn) return;
        switch (type) {
        case "step/start":
            turn.activity = "Thinking";
            turn.step = Number.isSafeInteger(data.step) ? data.step : 0;
            turn.preview = "";
            break;
        case "tool/call": turn.tools.set(data.callId, data.name); break;
        case "tool/result":
            if (!turn.tools.delete(data.message?.toolCallId ?? data.callId)) return;
            turn.activity = "Reviewing results";
            break;
        case "assistant/message":
            turn.activity = "Preparing reply";
            turn.preview = replyPreview(event);
            break;
        case "session/title": turn.title = cleanTitle(data.title); break;
        case "turn/start": break;
        default: return;
        }
        if (report) show(session, turn);
    }
    for (const session of ctx.get?.("sessions")?.list?.() ?? []) {
        // Replay only the active tail when the plugin attaches mid-turn.
        const events = [];
        for (let seq = session.seq - 1, first = Math.max(0, session.seq - 512); seq >= first; seq--) {
            const event = session.eventAt(seq);
            if (!event || event.type === "turn/end") break;
            events.push(event);
            if (event.type === "turn/start") break;
        }
        for (const event of events.reverse()) update(session, event, false);
        const turn = turns.get(session.id);
        if (turn) show(session, turn);
    }
    ctx.on("session/event", (session, event) => update(session, event));
    ctx.on("session/disposed", session => {
        turns.delete(session.id);
        const state = status.previousStatus("DeepSeek Harness", session.id).state;
        if (state === "done" || state === "error" || state === "interrupted") return;
        publish(session, "closed");
    });
}
