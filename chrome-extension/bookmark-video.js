function readBookmarkVideo(expected, targetTime) {
  const url = new URL(location.href);
  if (!["http:", "https:"].includes(url.protocol)) return {};
  const youtube = ["www.youtube.com", "music.youtube.com"].includes(url.hostname);
  const youtubeId = youtube ? url.searchParams.get("v") ?? url.pathname.match(/^\/(?:shorts|live|embed)\/([^/]+)\/?$/)?.[1] : "";
  if (youtube && !/^[\w-]{11}$/.test(youtubeId ?? "")) return {};
  if (expected && location.href !== expected.url) return { changed: true };
  const primary = youtube ? document.querySelector("ytd-reel-video-renderer[is-active] video, #movie_player video.html5-main-video, ytmusic-player video.html5-main-video") : null;
  if (youtube && (primary?.closest(".ad-showing") || (!primary && document.querySelector("#movie_player.ad-showing"))))
    return { youtubePage: true, ad: true };
  const videos = (primary ? [primary] : [...document.querySelectorAll("video")])
    .filter(video => !expected || (expected.source && video.currentSrc === expected.source));
  const ready = videos.filter(video => video.readyState >= 1 && (video.currentSrc || video.srcObject) && Number.isFinite(video.currentTime));
  const playing = ready.filter(video => !video.paused && !video.ended);
  const choices = playing.length ? playing : ready;
  if (choices.length !== 1) return { youtubePage: youtube, unavailable: videos.length > 0, ambiguous: choices.length > 1,
    loading: youtube && choices.length === 0 };
  const video = choices[0];
  const inRange = time => Array.from({ length: video.seekable.length }, (_, i) => i)
    .some(i => video.seekable.start(i) <= time && video.seekable.end(i) >= time);
  const seekable = Number.isFinite(video.duration) && video.duration > 0 && inRange(video.currentTime);
  if (targetTime !== undefined) {
    if (!Number.isFinite(video.duration) || !inRange(targetTime)) return {};
    return new Promise(resolve => {
      const finish = () => {
        clearTimeout(timeout);
        video.removeEventListener("seeked", finish);
        resolve({ opened: location.href === expected.url && video.currentSrc === expected.source &&
          !video.seeking && Math.abs(video.currentTime - targetTime) < 0.6 });
      };
      const timeout = setTimeout(finish, 1800);
      video.addEventListener("seeked", finish);
      try { video.currentTime = targetTime; } catch { finish(); }
    });
  }
  return { url: location.href, site: url.hostname, title: document.title.slice(0, 250),
    source: video.currentSrc, seconds: video.currentTime, seekable, playing: playing.length > 0,
    duration: Number.isFinite(video.duration) ? video.duration : 0, youtubeId: youtubeId || "" };
}
