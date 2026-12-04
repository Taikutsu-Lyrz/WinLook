importScripts("bookmarks.js");

const allowedHosts = new Set(["www.youtube.com", "music.youtube.com"]);

chrome.runtime.onMessage.addListener((message, sender, respond) => {
  if (message?.type !== "winlook-player" || sender.frameId !== 0 || !sender.tab) return false;
  const url = new URL(sender.url);
  if (url.protocol !== "https:" || !allowedHosts.has(url.hostname)) return false;

  (async () => {
    const { pairingKey } = await chrome.storage.local.get("pairingKey");
    if (!/^[a-f0-9]{64}$/.test(pairingKey ?? "")) return {};
    const response = await fetch("http://127.0.0.1:47381/v1/player", {
      method: "POST",
      headers: { Authorization: "Bearer " + pairingKey, "Content-Type": "application/json" },
      body: JSON.stringify({
        ...message.snapshot,
        tab: String(sender.tab.id),
        provider: url.hostname === "music.youtube.com" ? "YouTube Music" : "YouTube"
      }),
      credentials: "omit",
      cache: "no-store",
      signal: AbortSignal.timeout(1400)
    });
    return response.ok ? { ...await response.json(), connected: true } : {};
  })().then(respond, () => respond({}));
  return true;
});
