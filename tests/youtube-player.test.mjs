import test from "node:test";
import assert from "node:assert/strict";
import { readFileSync } from "node:fs";
import vm from "node:vm";

const script = readFileSync(new URL("../chrome-extension/player.js", import.meta.url), "utf8");
for (const music of [false, true]) {
  test((music ? "Music" : "YouTube") + " skips, restarts and rejects stale commands", async () => {
    const location = new URL("https://" + (music ? "music" : "www") + ".youtube.com/watch?v=abcdefghijk");
    const video = { currentSrc: "blob:test", currentTime: 35, duration: 60, seekable: { length: 1, start: () => 0 } };
    const clicks = [];
    const bar = { querySelectorAll(selector) {
      const kind = selector.includes(music ? ".next-button" : ".ytp-next-button") ? "next"
        : selector.includes(music ? ".previous-button" : ".ytp-prev-button") ? "previous" : null;
      return kind ? [{ isConnected: true, closest() {}, querySelector() {}, getAttribute() {},
        click() { clicks.push(kind); } }] : [];
    }};
    let tick, command, snapshot;
    const document = { addEventListener() {}, querySelectorAll: () => [],
      querySelector(selector) {
        if (selector.startsWith("video.")) return video;
        if (selector === (music ? "ytmusic-player-bar" : "#movie_player")) return bar;
        return null;
      }
    };
    const chrome = { runtime: { onMessage: { addListener() {} }, sendMessage(message) {
      snapshot = message.snapshot;
      return command;
    }}};
    vm.runInNewContext(script, { chrome, document, location, URL, navigator: { mediaSession: { metadata: { title: "Test" } } },
      setInterval(fn) { tick = fn; } });
    await new Promise(resolve => setImmediate(resolve));
    assert.ok(snapshot.previous && snapshot.next);
    command = { action: "previous", track: snapshot.id };
    await tick();
    assert.equal(video.currentTime, 0);
    await tick();
    command.action = "next";
    await tick();
    command.track = "oldvideo123";
    await tick();
    assert.deepEqual(clicks, ["previous", "next"]);
  });
}
