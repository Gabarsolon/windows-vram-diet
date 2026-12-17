// Chrome GPU Auto: Chrome on the RTX GPU while a real video plays (for RTX VSR / RTX Video HDR),
// on the integrated GPU otherwise. The native host sets the Windows GPU preference and ends
// Chrome's GPU process; Chrome starts a new one on the chosen GPU (about a 1 s black flash).
const HOST = "com.gabarsolon.chrome_gpu_auto";
const STALE_MS = 12000;          // a frame's report counts this long (heartbeat is 5 s)
const IDLE_MS = 10000;           // back to the iGPU this long after no video is visible
const PAUSED_MS = 30000;         // ... or this long while the visible video is only paused
const MAX_SWITCHES = 6;          // at most this many switches ...
const WINDOW_MS = 10 * 60000;    // ... in this window (guards against a switch loop)

async function load() {
  const s = await chrome.storage.session.get(["frames", "idleSince", "pref", "switches"]);
  const l = await chrome.storage.local.get(["enabled"]);
  return { frames: s.frames || {}, idleSince: s.idleSince ?? null, pref: s.pref ?? 0,
           switches: s.switches || [], enabled: l.enabled !== false };
}
const save = (st) => chrome.storage.session.set({ frames: st.frames, idleSince: st.idleSince, pref: st.pref, switches: st.switches });

function ask(cmd) {
  return new Promise((resolve) => {
    chrome.runtime.sendNativeMessage(HOST, { cmd }, (r) => {
      if (chrome.runtime.lastError) { console.warn("host:", chrome.runtime.lastError.message); resolve(null); }
      else resolve(r);
    });
  });
}

async function badge(st) {
  const text = !st.enabled ? "off" : st.pref === 2 ? "RTX" : st.pref === 1 ? "" : "?";
  await chrome.action.setBadgeText({ text });
  await chrome.action.setBadgeBackgroundColor({ color: st.enabled ? "#2e7d32" : "#757575" });
  await chrome.action.setTitle({ title: `Chrome GPU Auto: ${!st.enabled ? "auto mode off" :
    st.pref === 2 ? "on the RTX GPU (video playing)" : st.pref === 1 ? "on the integrated GPU" : "unknown"} - click for the menu` });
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

  let want = 0;
  if (st.enabled && playing && st.pref !== 2) want = 2;
  if (st.enabled && !playing && st.pref !== 1 && now - st.idleSince >= wait) want = 1;

  st.switches = st.switches.filter((t) => now - t < WINDOW_MS);
  if (want && st.switches.length < MAX_SWITCHES) {
    const r = await ask(want === 2 ? "dgpu" : "igpu");
    if (r && r.ok) { st.pref = r.pref; if (r.changed) st.switches.push(now); }
  }
  await save(st);
  await badge(st);

  // Short waits run on a timer (the worker stays alive that long); the 30 s alarm is the backup.
  clearTimeout(timer);
  if (st.enabled && !playing && st.pref !== 1) {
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

// Popup: toggle auto mode, or switch by hand. A manual switch turns auto mode off, else the
// next evaluation would undo it.
chrome.runtime.onMessage.addListener((m, sender, reply) => {
  if (m?.type !== "popup") return;
  (async () => {
    if (m.action === "toggle") {
      const { enabled } = await chrome.storage.local.get("enabled");
      await chrome.storage.local.set({ enabled: enabled === false });
      await evaluate();
    } else if (m.action === "dgpu" || m.action === "igpu") {
      await chrome.storage.local.set({ enabled: false });
      await (chain = chain.then(async () => {
        const r = await ask(m.action);
        if (r && r.ok) await chrome.storage.session.set({ pref: r.pref });
      }).catch((e) => console.error(e)));
      await evaluate();
    } else await evaluate();
    const st = await load();
    reply({ enabled: st.enabled, pref: st.pref });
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
