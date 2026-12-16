// Reports to the background whether this frame has a real video: "playing", "paused", or "none".
// "Real" = has sound, at least MIN_HEIGHT lines, and drawn reasonably large;
// muted feed previews and tiny thumbnails do not count.
const MIN_HEIGHT = 360;      // video's own height in pixels
const MIN_BOX = 320;         // element's drawn width in CSS pixels
const BEAT_MS = 5000;

function videoState() {
  // A tab in the background, a minimized or fully covered window: nothing to upscale.
  // Picture-in-picture still shows the video while the page is hidden.
  if (document.visibilityState !== "visible" && !document.pictureInPictureElement) return "none";
  let state = "none";
  for (const v of document.querySelectorAll("video")) {
    if (v.ended || v.readyState < 2) continue;
    if (v.muted || v.volume === 0) continue;
    if (v.videoHeight < MIN_HEIGHT) continue;
    const r = v.getBoundingClientRect();
    if (r.width < MIN_BOX || r.height < MIN_BOX * 9 / 16) continue;
    if (!v.paused && v.readyState >= 3) return "playing";
    state = "paused";
  }
  return state;
}

let last = "none";
function report(force) {
  const state = videoState();
  if (!force && state === last && state === "none") return;   // nothing to repeat while idle
  last = state;
  try { chrome.runtime.sendMessage({ type: "video", state }); } catch (_) { /* extension reloaded */ }
}

// Media events do not bubble; catch them on the way down.
for (const ev of ["playing", "pause", "ended", "emptied", "volumechange", "resize"]) {
  document.addEventListener(ev, () => report(true), true);
}
// Leaving the page (navigation inside the tab, closing): say so at once.
// Tab switched, window minimized or covered, picture-in-picture opened or closed: report at once.
document.addEventListener("visibilitychange", () => report(true));
document.addEventListener("enterpictureinpicture", () => report(true), true);
document.addEventListener("leavepictureinpicture", () => report(true), true);
addEventListener("pagehide", () => { try { chrome.runtime.sendMessage({ type: "video", state: "none" }); } catch (_) {} });
setInterval(() => report(false), BEAT_MS);   // heartbeat while a video is there keeps the background informed
