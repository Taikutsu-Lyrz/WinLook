importScripts("bookmark-video.js");

// The worker inspects a page only on an explicit request from the paired pill.
const bookmarkChoices = new Map();
const bookmarkEndpoint = "http://127.0.0.1:47381/v1/bookmarks";
const bookmarkAlarm = "bookmarks-connection";
let bookmarkPolling = false;

const delayBookmark = milliseconds => new Promise(resolve => setTimeout(resolve, milliseconds));

async function sampleBookmark(tabId, expected, targetTime, documentId) {
  try {
    const [frame] = await chrome.scripting.executeScript({
      target: documentId ? { tabId, documentIds: [documentId] } : { tabId },
      func: readBookmarkVideo, args: [expected ?? null, targetTime ?? null].slice(0, targetTime === undefined ? 1 : 2)
    });
    return { ...(frame?.result ?? {}), documentId: frame?.documentId };
  } catch {
    if (targetTime === undefined) {
      try {
        const captured = await chrome.tabs.sendMessage(tabId, { type: "winlook-bookmark-sample", expected: expected ?? null },
          documentId ? { documentId } : { frameId: 0 });
        if (captured) return captured;
      } catch {}
    }
    return { inaccessible: true };
  }
}

async function sourceKey(video) {
  const identity = `${video.source}\n${Math.round(video.duration * 1000)}`;
  const digest = await crypto.subtle.digest("SHA-256", new TextEncoder().encode(identity));
  return [...new Uint8Array(digest)].map(byte => byte.toString(16).padStart(2, "0")).join("");
}

async function savedVideo(video) {
  return { title: video.title || video.site, url: video.url, site: video.site, seconds: video.seconds,
    youtubeId: video.youtubeId, seekable: video.seekable,
    sourceKey: video.youtubeId || !video.source ? "" : await sourceKey(video) };
}

function readArticle(expectedUrl, progress, section, sectionOffset) {
  if (expectedUrl && location.href !== expectedUrl) return { changed: true };
  const root = document.querySelector("article, main, [role='main']") ?? document.body;
  const scroll = document.scrollingElement;
  if (!scroll || !root) return {};
  const extent = Math.max(0, scroll.scrollHeight - scroll.clientHeight);
  const headings = [...root.querySelectorAll("h1, h2, h3, h4")];
  const headingText = heading => heading.textContent.trim().replace(/\s+/g, " ").slice(0, 150);
  if (expectedUrl) {
    if (document.readyState !== "complete" || (!extent && progress > 0)) return {};
    const matches = section && Number.isFinite(sectionOffset)
      ? headings.filter(heading => headingText(heading) === section && heading.getBoundingClientRect().height)
      : [];
    const top = matches.length === 1
      ? Math.max(0, Math.min(extent, scroll.scrollTop + matches[0].getBoundingClientRect().top + sectionOffset))
      : extent * progress;
    window.scrollTo({ top, behavior: "instant" });
    return { opened: Math.abs(scroll.scrollTop - top) <= 2 };
  }
  if (root.textContent.trim().length < 160 || !root.querySelector("p")) return {};
  let currentSection = "";
  let closest = -Infinity;
  for (const heading of headings) {
    const bounds = heading.getBoundingClientRect();
    if (bounds.height && bounds.top <= 100 && bounds.top > closest) {
      closest = bounds.top;
      currentSection = headingText(heading);
    }
  }
  return { kind: "article", url: location.href, title: document.title.slice(0, 250),
    progress: extent ? Math.max(0, Math.min(1, scroll.scrollTop / extent)) : 0,
    section: currentSection, sectionOffset: currentSection ? -closest : null };
}

async function articleInTab(tabId, ...args) {
  try {
    const [frame] = await chrome.scripting.executeScript({ target: { tabId }, func: readArticle, args });
    return frame?.result ?? {};
  } catch { return {}; }
}

function manualBookmark(tab, reason, pdf = false) {
  const url = tab?.url ?? "";
  const allowed = /^https?:\/\//i.test(url) || (pdf && /^file:\/\//i.test(url));
  return { manual: { url: allowed ? url.slice(0, 8192) : "", title: allowed ? (tab?.title ?? "").slice(0, 250) : "",
    reason, pdf } };
}

async function discoverBookmark(includeReading = false) {
  bookmarkChoices.clear();
  const recentWindow = await chrome.windows.getLastFocused({ populate: true, windowTypes: ["normal", "popup", "app"] })
    .catch(() => null);
  const active = recentWindow?.tabs?.find(tab => tab.active)
    ?? (await chrome.tabs.query({ active: true, lastFocusedWindow: true }))[0];
  let current = active?.id === undefined ? {} : await sampleBookmark(active.id);
  if (current.youtubePage && current.loading) {
    for (let retry = 0; retry < 3 && current.loading; ++retry) {
      await delayBookmark(350);
      current = await sampleBookmark(active.id);
    }
  }
  if (current.ad) return { error: "The YouTube ad is playing. Try again when your video starts." };
  if (current.url && (current.playing || current.youtubeId)) return { video: await savedVideo(current) };
  if (current.youtubePage && current.loading) return { error: "YouTube is still loading the video. Try again in a moment." };
  if (current.ambiguous) {
    const reason = "More than one video is available in the active tab.";
    return includeReading ? manualBookmark(active, reason) : { error: reason };
  }
  if (includeReading && !current.url && active?.id !== undefined) {
    const url = active.url ? new URL(active.url) : null;
    if (url && /\.pdf$/i.test(url.pathname))
      return manualBookmark(active, "Enter the page shown in your PDF viewer.", true);
    if (!current.inaccessible && !current.unavailable && url && /^https?:$/.test(url.protocol)) {
      const article = await articleInTab(active.id);
      if (article.url === url.href) return { reading: article };
    }
  }
  const tabs = (await chrome.tabs.query({ discarded: false }))
    .filter(tab => tab.id !== active?.id && /^https?:/.test(tab.url ?? "")).slice(0, 40);
  const candidates = (await Promise.all(tabs.map(async tab => ({ tab, video: await sampleBookmark(tab.id) }))))
    .filter(({ video }) => video.url && video.playing);
  if (candidates.length > 1) {
    return { candidates: candidates.map(({ tab, video }) => {
      const choice = crypto.randomUUID();
      bookmarkChoices.set(choice, { tabId: tab.id, documentId: video.documentId, url: video.url,
        source: video.source, youtubeId: video.youtubeId, expires: Date.now() + 60000 });
      setTimeout(() => bookmarkChoices.delete(choice), 60000);
      return { choice, title: video.title || video.site, site: video.site };
    }) };
  }
  if (candidates.length) return { video: await savedVideo(candidates[0].video) };
  if (current.url) return { video: await savedVideo(current) };
  if (includeReading)
    return manualBookmark(active, current.unavailable ? "The player doesn’t expose a playback position."
      : "Chrome couldn’t read a position. Save the link here or allow the site in the Chrome companion.");
  if (current.unavailable) return { error: "The active player doesn’t expose a playback position." };
  if (current.inaccessible) return { error: "No accessible video. For other sites, allow access in the Chrome companion." };
  return { error: "No playable video found. Embedded players may be inaccessible." };
}

async function captureBookmark(choice) {
  const target = bookmarkChoices.get(choice);
  bookmarkChoices.clear();
  if (!target || Date.now() > target.expires) return { error: "The video choice expired. Try again." };
  const video = await sampleBookmark(target.tabId, target, undefined, target.documentId);
  if (!video.url || video.youtubeId !== target.youtubeId) return { error: "The selected video changed or closed. Try again." };
  return { video: await savedVideo(video) };
}

async function reopenBookmark(command) {
  const url = new URL(command.url);
  if (command.kind === "pdf") {
    const web = ["http:", "https:"].includes(url.protocol) && url.hostname;
    const localPdf = url.protocol === "file:" && !url.hostname && /\.pdf$/i.test(url.pathname);
    if ((!web && !localPdf) || url.username || url.password || !/^#page=[1-9]\d{0,5}$/.test(url.hash))
      return { error: "This PDF bookmark has an unsupported page URL." };
    try {
      await chrome.tabs.create({ url: url.href });
      return { opened: true };
    } catch {
      return { pdfOpenFailed: true };
    }
  }
  if (!["http:", "https:"].includes(url.protocol) || url.username || url.password)
    return { error: "This bookmark has an unsupported page URL." };
  const tab = await chrome.tabs.create({ url: url.href });
  if (command.kind === "article") {
    const failure = { error: "Article opened without scrolling. Your saved position is still available." };
    const origin = url.protocol + "//" + url.hostname + "/*";
    if (!(command.progress >= 0 && command.progress <= 1) || !await chrome.permissions.contains({ origins: [origin] }))
      return failure;
    const until = Date.now() + 9500;
    while (Date.now() < until) {
      const result = await articleInTab(tab.id, url.href, command.progress, command.section ?? "", command.sectionOffset ?? null);
      if (result.opened) return { opened: true };
      if (result.changed) return failure;
      await delayBookmark(300);
    }
    return failure;
  }
  const failure = { error: "Page opened. Chrome couldn’t seek to the bookmarked video; the saved time is still available." };
  if (!command.seekable || !/^[a-f0-9]{64}$/.test(command.sourceKey ?? "") || !Number.isFinite(command.seconds))
    return failure;
  const origin = url.protocol + "//" + url.hostname + "/*";
  if (!await chrome.permissions.contains({ origins: [origin] })) return failure;
  const until = Date.now() + 11000;
  while (Date.now() < until) {
    const video = await sampleBookmark(tab.id);
    if (video.url && video.url !== url.href) return failure;
    if (video.url && await sourceKey(video) === command.sourceKey) {
      const result = await sampleBookmark(tab.id, video, command.seconds, video.documentId);
      if (result.opened) return { opened: true };
    }
    await delayBookmark(300);
  }
  return failure;
}

async function bookmarkPost(body, key) {
  const response = await fetch(bookmarkEndpoint, {
    method: "POST",
    headers: { Authorization: "Bearer " + key, "Content-Type": "application/json" },
    body: JSON.stringify(body), credentials: "omit", cache: "no-store",
    signal: AbortSignal.timeout(14500)
  });
  return response.ok ? response.json() : {};
}

async function pollBookmarks() {
  if (bookmarkPolling) return;
  bookmarkPolling = true;
  try {
    while (true) {
      const { pairingKey } = await chrome.storage.local.get("pairingKey");
      if (!/^[a-f0-9]{64}$/.test(pairingKey ?? "")) return;
      try {
        const command = await bookmarkPost({ type: "poll" }, pairingKey);
        if (command.request) {
          let result;
          try {
            if (command.action === "discover") result = await discoverBookmark(command.pages === true);
            else if (command.action === "capture") result = await captureBookmark(command.choice);
            else if (command.action === "open") result = await reopenBookmark(command);
          } catch { result = { error: "Chrome couldn’t complete the bookmark action." }; }
          await bookmarkPost({ type: "result", request: command.request, result: result ?? {} }, pairingKey);
        } else if (!command.enabled) {
          await delayBookmark(4000);
        }
      } catch { await delayBookmark(4000); }
    }
  } finally { bookmarkPolling = false; }
}

function startBookmarks() {
  void chrome.alarms.create(bookmarkAlarm, { periodInMinutes: 0.5 });
  void pollBookmarks();
}
chrome.runtime.onInstalled.addListener(startBookmarks);
chrome.runtime.onStartup.addListener(startBookmarks);
chrome.alarms.onAlarm.addListener(alarm => { if (alarm.name === bookmarkAlarm) void pollBookmarks(); });
chrome.storage.onChanged.addListener((changes, area) => { if (area === "local" && changes.pairingKey) startBookmarks(); });
void pollBookmarks();
