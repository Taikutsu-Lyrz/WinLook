(() => {
  const music = location.hostname === "music.youtube.com";
  const validId = /^[A-Za-z0-9_-]{11}$/;
  let running = false;
  let failed = false;
  let confirmation = null;
  let lastPlayerId = "";
  let previousPlayerId = ""; // One in-memory fallback for same-tab YouTube navigation.
  let waveformJob = null;

  function analyzeSource(video, track) {
    if (waveformJob?.track !== track) {
      waveformJob?.controller?.abort();
      waveformJob = { track, url: "", controller: null, result: null, nextReport: 0, retryAt: 0, attempts: 0 };
    }
    const job = waveformJob;
    if (job.result || job.attempts >= 3 || video.mediaKeys || !Number.isFinite(video.duration) ||
        video.duration <= 0 || video.duration > 720) return;
    const url = new URL(video.currentSrc, location.origin);
    if (url.protocol !== "https:" || (url.origin !== location.origin &&
        !url.hostname.endsWith(".googlevideo.com"))) return;
    if (job.url !== url.href) {
      job.controller?.abort();
      job.controller = null;
      job.url = url.href;
      job.retryAt = 0;
    }
    if (job.controller || Date.now() < job.retryAt) return;
    const controller = new AbortController();
    const expectedDuration = video.duration;
    job.controller = controller;
    ++job.attempts;
    const maxBytes = 24 * 1024 * 1024;
    const timeout = setTimeout(() => controller.abort(), 15000);
    (async () => {
      const response = await fetch(url, { credentials: "omit", cache: "force-cache", redirect: "error",
        signal: controller.signal });
      if (!response.ok || !response.body || Number(response.headers.get("content-length")) > maxBytes) return;
      const reader = response.body.getReader();
      const chunks = [];
      let total = 0;
      while (true) {
        const { done, value } = await reader.read();
        if (done) break;
        total += value.length;
        if (total > maxBytes) {
          await reader.cancel();
          return;
        }
        chunks.push(value);
      }
      const bytes = new Uint8Array(total);
      let offset = 0;
      for (const chunk of chunks) {
        bytes.set(chunk, offset);
        offset += chunk.length;
      }
      if (waveformJob !== job || job.controller !== controller || controller.signal.aborted || video.mediaKeys) return;
      const context = new OfflineAudioContext(1, 1, 16000);
      const audio = await context.decodeAudioData(bytes.buffer);
      if (waveformJob !== job || job.controller !== controller || controller.signal.aborted || video.mediaKeys ||
          Math.abs(audio.duration - expectedDuration) > 1.25) return;
      const peaks = new Array(240).fill(0);
      for (let channel = 0; channel < Math.min(2, audio.numberOfChannels); ++channel) {
        const samples = audio.getChannelData(channel);
        for (let bin = 0; bin < peaks.length; ++bin) {
          const first = Math.floor(bin * samples.length / peaks.length);
          const last = Math.floor((bin + 1) * samples.length / peaks.length);
          let peak = peaks[bin] / 255;
          for (let i = first; i < last; ++i) peak = Math.max(peak, Math.abs(samples[i]));
          peaks[bin] = Math.min(255, Math.round(peak * 255));
        }
      }
      job.result = { duration: Math.round(audio.duration * 1000), peaks };
    })().catch(() => {}).finally(() => {
      clearTimeout(timeout);
      if (job.controller === controller) {
        job.controller = null;
        job.retryAt = Date.now() + 15000;
      }
    });
  }

  function idFrom(value) {
    if (!value) return "";
    try {
      const url = new URL(value, location.origin);
      const id = url.protocol === "https:" && url.hostname === location.hostname &&
        url.pathname === "/watch" ? url.searchParams.get("v") : "";
      return validId.test(id ?? "") ? id : "";
    } catch {
      return "";
    }
  }

  function likeControl() {
    if (music) {
      const wrapper = document.querySelector("ytmusic-player-bar ytmusic-like-button-renderer");
      if (!wrapper) return null;
      const button = wrapper.querySelector("#button-shape-like button, #like-button button, #like-button");
      const state = wrapper.getAttribute("like-status");
      if (button && ["LIKE", "INDIFFERENT", "DISLIKE"].includes(state))
        return { button, favorite: state === "LIKE" };
      const pressed = button?.getAttribute("aria-pressed");
      if (pressed === "true" || pressed === "false")
        return { button, favorite: pressed === "true" };
      return null;
    }

    const button = document.querySelector(
      "ytd-watch-metadata #segmented-like-button button[aria-pressed], " +
      "ytd-watch-metadata like-button-view-model button[aria-pressed], " +
      "ytd-watch-metadata #like-button button[aria-pressed]"
    );
    return button ? { button, favorite: button.getAttribute("aria-pressed") === "true" } : null;
  }

  function queueFor(currentId) {
    const rows = document.querySelectorAll(music
      ? "ytmusic-player-queue ytmusic-player-queue-item, ytmusic-player-queue ytmusic-responsive-list-item-renderer"
      : "ytd-playlist-panel-renderer ytd-playlist-panel-video-renderer");
    const candidates = [];
    const ids = new Set();
    for (const row of rows) {
      const link = Array.from(row.querySelectorAll("a[href]")).find(item => idFrom(item.href));
      const dataId = row.getAttribute("video-id") ?? row.getAttribute("data-video-id") ?? "";
      const id = link ? idFrom(link.href) : validId.test(dataId) ? dataId : "";
      const title = row.querySelector("#video-title, .song-title, .title")?.textContent?.trim()
        || link?.textContent?.trim() || "";
      const control = link ?? row.querySelector("ytmusic-play-button-renderer button, button.play-button");
      if (!id || !title || !control || ids.has(id)) continue;
      ids.add(id);
      candidates.push({ id, title, control });
    }
    const current = candidates.findIndex(item => item.id === currentId);
    // YouTube Music can expose a play queue without keeping the active row in the DOM.
    return { before: current > 0 ? candidates[current - 1]?.control : null,
      after: current >= 0 ? candidates[current + 1]?.control : null,
      queue: candidates.slice(current + 1, current + 31).filter(item => item.id !== currentId) };
  }

  function available(scope, selectors) {
    for (const candidate of scope?.querySelectorAll(selectors) ?? []) {
      const button = candidate.querySelector("button") ?? candidate;
      if (button.isConnected && !button.disabled && button.getAttribute("aria-disabled") !== "true" &&
          !button.closest("[hidden], [aria-hidden='true']")) return button;
    }
    return null;
  }

  function label(button) {
    return [button?.getAttribute("aria-label"), button?.getAttribute("title"),
      button?.getAttribute("data-tooltip-text")].filter(Boolean).join(" ").toLowerCase();
  }

  function pressed(button) {
    const value = button?.getAttribute("aria-pressed");
    if (value === "true" || value === "false") return value === "true";
    if (!button) return null;
    const name = label(button);
    if (/turn off|disable|shuffle on|loop on/.test(name)) return true;
    if (/turn on|enable|shuffle off|loop off/.test(name)) return false;
    return button.hasAttribute("active") || button.classList.contains("style-default-active");
  }

  function repeatState(button) {
    const tags = [button.getAttribute("repeat-mode"), button.getAttribute("data-repeat-mode"),
      button.getAttribute("icon"), button.querySelector("[icon]")?.getAttribute("icon"), label(button)]
      .filter(Boolean).join(" ").toLowerCase();
    if (/repeat[\s_:-]*(?:mode[\s_:-]*)?(?:one|track|1)|repeat single/.test(tags)) return 1;
    if (/repeat[\s_:-]*(?:mode[\s_:-]*)?(?:all|list|queue)|loop playlist/.test(tags) && pressed(button)) return 2;
    return pressed(button) ? 2 : 0;
  }

  function transport(video, before, after) {
    const bar = document.querySelector(music ? "ytmusic-player-bar" : "#movie_player");
    const queue = music ? bar : document.querySelector("ytd-playlist-panel-renderer");
    const shuffle = available(queue, "#shuffle, #shuffle-button, .shuffle, .shuffle-button, " +
      "button[aria-label^='Shuffle' i], button[aria-label^='Turn off shuffle' i]");
    const repeat = available(queue, "#repeat, #loop-button, .repeat, .repeat-button, " +
      "button[aria-label^='Repeat' i], button[aria-label^='Loop playlist' i]");
    const previous = available(bar, music ? ".previous-button, #previous-button, button[aria-label^='Previous' i]"
      : ".ytp-prev-button") ?? before;
    const next = available(bar, music ? ".next-button, #next-button, button[aria-label^='Next' i]"
      : ".ytp-next-button") ?? after;
    return { video, shuffle, repeat, previous, next, seek: Number.isFinite(video.duration) && video.seekable.length > 0,
      repeatMode: repeat ? repeatState(repeat) : video.loop ? 1 : 0 };
  }

  function readPlayer() {
    const video = document.querySelector("video.html5-main-video, video");
    const id = idFrom(location.href);
    if (!id || !video?.currentSrc || document.querySelector("#movie_player.ad-showing")) return null;
    const title = navigator.mediaSession?.metadata?.title?.trim()
      || document.querySelector(music ? "ytmusic-player-bar .title" : "ytd-watch-metadata h1")?.textContent?.trim()
      || "";
    if (!title) return null;
    const like = likeControl();
    if (confirmation) {
      if (confirmation.track !== id || like?.favorite === confirmation.enabled) {
        confirmation = null;
      } else if (Date.now() >= confirmation.expires) {
        failed = true;
        confirmation = null;
      }
    }
    if (id !== lastPlayerId) {
      previousPlayerId = lastPlayerId;
      lastPlayerId = id;
    }
    const { queue, before, after } = queueFor(id);
    const controls = transport(video, before, after);
    const metadata = navigator.mediaSession?.metadata;
    return {
      snapshot: { id, title, playing: !video.paused && !video.ended, canSetPlaying: true, favorite: like?.favorite ?? null,
        songTitle: metadata?.title?.trim() || "", artist: metadata?.artist?.trim()?.replace(/\s+-\s+Topic$/i, "") || "",
        album: metadata?.album?.trim() || "",
        durationMs: Number.isFinite(video.duration) ? Math.round(video.duration * 1000) : 0,
        positionMs: Math.round(video.currentTime * 1000),
        shuffle: pressed(controls.shuffle), repeatMode: controls.repeatMode,
        seek: controls.seek, previous: Boolean(controls.previous || previousPlayerId), next: Boolean(controls.next),
        queue: queue.map(({ id: itemId, title: itemTitle }) => ({ id: itemId, title: itemTitle })),
        commandFailed: failed },
      queue,
      like,
      controls
    };
  }

  async function update() {
    if (running) return;
    const player = readPlayer();
    if (!player) return;
    running = true;
    try {
      if (waveformJob?.track === player.snapshot.id && waveformJob.result &&
          Date.now() >= waveformJob.nextReport) {
        player.snapshot.waveform = waveformJob.result;
        waveformJob.nextReport = Date.now() + 12000;
      }
      const command = await chrome.runtime.sendMessage({ type: "winlook-player", snapshot: player.snapshot });
      failed = false;
      if (command?.connected) analyzeSource(player.controls.video, player.snapshot.id);
      if (!command?.action) return;
      if (command.track !== idFrom(location.href)) return;
      const current = readPlayer();
      if (!current || current.snapshot.id !== command.track) return;
      if (command.action === "favorite" && typeof command.enabled === "boolean") {
        if (!current.like || current.like.button.disabled) {
          failed = true;
        } else if (current.like.favorite !== command.enabled) {
          confirmation = { track: command.track, enabled: command.enabled, expires: Date.now() + 2400 };
          current.like.button.click();
        }
      } else if (command.action === "set-playing" && typeof command.playing === "boolean") {
        const { video } = current.controls;
        if (!command.playing) {
          video.pause();
        } else if (video.paused || video.ended) {
          // Keep sampling the player even if buffering delays the play promise.
          video.play().catch(() => {
            if (video.isConnected && command.track === idFrom(location.href)) failed = true;
          });
        }
      } else if (command.action === "play") {
        const item = current.queue.find(entry => entry.id === command.id);
        if (item?.control?.isConnected) item.control.click();
        else failed = true;
      } else if (command.action === "next") {
        if (current.controls.next?.isConnected) current.controls.next.click();
        else failed = true;
      } else if (command.action === "previous") {
        const { video, previous, seek } = current.controls;
        if (seek && video.currentTime - video.seekable.start(0) >= 5) video.currentTime = video.seekable.start(0);
        else if (previous?.isConnected) previous.click();
        else if (previousPlayerId) location.assign("/watch?v=" + previousPlayerId);
        else if (seek && video.currentTime > video.seekable.start(0)) video.currentTime = video.seekable.start(0);
        else failed = true;
      } else if (command.action === "shuffle") {
        if (current.controls.shuffle) current.controls.shuffle.click();
        else failed = true;
      } else if (command.action === "repeat") {
        const { video, repeat } = current.controls;
        if (repeat) repeat.click();
        else video.loop = !video.loop;
      }
    } catch {
      failed = true;
    } finally {
      running = false;
    }
  }

  document.addEventListener("yt-navigate-finish", update);
  chrome.runtime.onMessage.addListener((message, sender, respond) => {
    if (message?.type === "winlook-bookmark-sample" && sender.id === chrome.runtime.id)
      respond(readBookmarkVideo(message.expected));
  });
  document.addEventListener("play", update, true);
  document.addEventListener("pause", update, true);
  setInterval(update, 900);
  update();
})();
