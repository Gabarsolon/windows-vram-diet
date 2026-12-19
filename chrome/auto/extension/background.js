// Chrome GPU Auto: moves Chrome between the dedicated and the integrated GPU. The native host sets
// the Windows GPU preference and ends Chrome's GPU process; Chrome starts a new one on the chosen
// GPU (about a 1 s black flash). Two independent rules, each with its own checkbox:
//   byVideo: the dedicated GPU only while a real video plays.
//   byVram:  the integrated GPU while the dedicated GPU's VRAM is almost full (a game is running).
// Chrome is on the dedicated GPU when every rule that is on allows it. Both off: no automatic moves.
const HOST = "com.gabarsolon.chrome_gpu_auto";
const STALE_MS = 12000;          // a frame's report counts this long (heartbeat is 5 s)
const IDLE_MS = 10000;           // back to the iGPU this long after no video is visible
const PAUSED_MS = 30000;         // ... or this long while the visible video is only paused
const MAX_SWITCHES = 6;          // at most this many switches ...
const WINDOW_MS = 10 * 60000;    // ... in this window (guards against a switch loop)
const VRAM_MS = 15000;           // a VRAM reading counts this long
const VRAM_BACK = 15;            // "full" ends this many points under the threshold: moving Chrome
                                 // away frees VRAM itself, which must not bring it straight back

async function load() {
  const s = await chrome.storage.session.get(["frames", "idleSince", "pref", "switches", "vram", "full"]);
  const l = await chrome.storage.local.get(["byVideo", "byVram", "threshold"]);
  return { frames: s.frames || {}, idleSince: s.idleSince ?? null, pref: s.pref ?? 0,
           switches: s.switches || [], byVideo: l.byVideo !== false,
           vram: s.vram ?? null, full: s.full === true, byVram: l.byVram === true, threshold: l.threshold ?? 90 };
}
const save = (st) => chrome.storage.session.set({ frames: st.frames, idleSince: st.idleSince, pref: st.pref, switches: st.switches,
  vram: st.vram, full: st.full });

function ask(cmd) {
  return new Promise((resolve) => {
    chrome.runtime.sendNativeMessage(HOST, { cmd }, (r) => {
      if (chrome.runtime.lastError) { console.warn("host:", chrome.runtime.lastError.message); resolve(null); }
      else resolve(r);
    });
  });
}

async function badge(st) {
  const on = st.byVideo || st.byVram;
  const text = !on ? "off" : st.pref === 2 ? "dGPU" : st.pref === 1 ? "" : "?";
  await chrome.action.setBadgeText({ text });
  await chrome.action.setBadgeBackgroundColor({ color: on ? "#2e7d32" : "#757575" });
  await chrome.action.setTitle({ title: `Chrome GPU Auto: ${!on ? "automatic moves off" :
    st.pref === 2 ? "on the dedicated GPU" : st.pref === 1 ? "on the integrated GPU" : "unknown"} - click for the menu` });
}

// Reads the dedicated GPU's VRAM use and updates st.full. st.vram is null when it cannot be read.
async function readVram(st, maxAge) {
  if (!st.vram || Date.now() - st.vram.t >= maxAge) {
    const r = await ask("vram");
    st.vram = r && r.ok && r.vramTotal ? { t: Date.now(), used: r.vramUsed, total: r.vramTotal } : null;
  }
  if (!st.vram) { st.full = false; return; }
  const pct = st.vram.used / st.vram.total * 100;
  if (pct >= st.threshold) st.full = true;
  else if (pct < st.threshold - VRAM_BACK) st.full = false;
}

let chain = Promise.resolve();   // one evaluation at a time
function evaluate(mutate) { chain = chain.then(() => run(mutate)).catch((e) => console.error(e)); return chain; }

async function run(mutate) {
  const st = await load();
  if (mutate) mutate(st);
  const now = Date.now();
  for (const k of Object.keys(st.frames)) {
    const f = st.frames[k];
    if (typeof f !== "object" || now - f.t > STALE_MS) delete st.frames[k];
  }
  if (!st.pref) { const r = await ask("status"); if (r && r.ok) st.pref = r.pref; }

  const states = Object.values(st.frames).map((f) => f.state);
  const playing = states.includes("playing");
  const wait = states.includes("paused") ? PAUSED_MS : IDLE_MS;
  if (playing) st.idleSince = null;
  else if (st.idleSince === null) st.idleSince = now;

  // With the video rule on, no video and Chrome already on the integrated GPU, VRAM decides nothing:
  // do not read it, so the dedicated GPU can sleep.
  if (st.byVram && (!st.byVideo || playing || st.pref !== 1)) await readVram(st, VRAM_MS);

  let want = 0;
  if (st.byVram && st.vram && st.full) want = 1;
  else if (st.byVideo) {
    if (playing) want = 2;
    else if (now - st.idleSince >= wait) want = 1;
  } else if (st.byVram && st.vram) want = 2;   // unreadable VRAM: stay put
  if (want === st.pref) want = 0;

  st.switches = st.switches.filter((t) => now - t < WINDOW_MS);
  if (want && st.switches.length < MAX_SWITCHES) {
    const r = await ask(want === 2 ? "dgpu" : "igpu");
    if (r && r.ok) { st.pref = r.pref; if (r.changed) st.switches.push(now); }
  }
  await save(st);
  await badge(st);

  // Short waits run on a timer (the worker stays alive that long); the 30 s alarm is the backup.
  clearTimeout(timer);
  if (st.byVideo && !playing && st.pref !== 1) {
    const left = st.idleSince + wait - now;
    // paused pages keep sending heartbeats, so the worker stays alive for the 30 s wait too
    if (left > 0 && left < 60000) timer = setTimeout(() => evaluate(), left + 300);
  }
}
let timer = 0;

chrome.runtime.onMessage.addListener((m, sender) => {
  if (m?.type !== "video" || !sender.tab) return;
  const key = `${sender.tab.id}:${sender.frameId}`;
  evaluate((st) => {
    if (m.state === "playing" || m.state === "paused") st.frames[key] = { t: Date.now(), state: m.state };
    else delete st.frames[key];
  });
});
chrome.tabs.onRemoved.addListener((tabId) =>
  evaluate((st) => { for (const k of Object.keys(st.frames)) if (k.startsWith(`${tabId}:`)) delete st.frames[k]; }));

// Popup: change the rules, or switch by hand. A manual switch turns both rules off, else the
// next evaluation would undo it.
chrome.runtime.onMessage.addListener((m, sender, reply) => {
  if (m?.type !== "popup") return;
  (async () => {
    if (m.action === "dgpu" || m.action === "igpu") {
      await chrome.storage.local.set({ byVideo: false, byVram: false });
      await (chain = chain.then(async () => {
        const r = await ask(m.action);
        if (r && r.ok) await chrome.storage.session.set({ pref: r.pref });
      }).catch((e) => console.error(e)));
      await evaluate();
    } else if (m.action === "settings") {
      await chrome.storage.local.set({ byVideo: m.byVideo, byVram: m.byVram, threshold: m.threshold });
      await evaluate((st) => { st.full = false; });   // judge the new threshold afresh
    } else {
      await evaluate((st) => { st.vram = null; });
    }
    let st;
    await (chain = chain.then(async () => {
      st = await load();
      if (!st.vram) { await readVram(st, 0); await save(st); }   // the popup shows it in every mode
    }).catch((e) => console.error(e)));
    reply(st && { byVideo: st.byVideo, byVram: st.byVram, pref: st.pref, threshold: st.threshold, vram: st.vram });
  })();
  return true;   // async reply
});

chrome.alarms.onAlarm.addListener((a) => { if (a.name === "tick") evaluate(); });
function start() {
  chrome.alarms.create("tick", { periodInMinutes: 0.5 });
  evaluate((st) => { st.pref = 0; });   // re-read the real preference on browser start
}
chrome.runtime.onStartup.addListener(start);
chrome.runtime.onInstalled.addListener(start);
