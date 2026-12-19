const $ = (id) => document.getElementById(id);

function render(st) {
  if (!st) { $("status").textContent = "Extension not responding"; return; }
  $("dgpu").classList.toggle("on", st.pref === 2);
  $("igpu").classList.toggle("on", st.pref === 1);
  // Chrome reads the popup from disk each time but keeps the old background until a reload.
  if (st.byVram === undefined) {
    const b = document.createElement("button");
    b.textContent = "Extension updated: click to reload";
    b.addEventListener("click", () => chrome.runtime.reload());
    $("status").replaceChildren(b);
    return;
  }
  $("byVideo").checked = st.byVideo;
  $("status").textContent = "Now: " + (st.pref === 2 ? "dedicated GPU" : st.pref === 1 ? "integrated GPU" : "unknown") +
    (st.vram ? `, VRAM ${Math.round(st.vram.used / st.vram.total * 100)}% full` : ", VRAM unknown");
  $("byVram").checked = st.byVram;
  if (document.activeElement !== $("threshold")) $("threshold").value = st.threshold;   // not while it is being moved
  $("pct").textContent = $("threshold").value;
  $("threshold").disabled = !st.byVram;
  $("limit").classList.toggle("off", $("threshold").disabled);
}

function send(action) {
  document.querySelectorAll("button, input").forEach((e) => (e.disabled = true));
  chrome.runtime.sendMessage({ type: "popup", action }, (st) => {
    document.querySelectorAll("button, input").forEach((e) => (e.disabled = false));
    render(chrome.runtime.lastError ? null : st);
  });
}

// The slider stays enabled while it saves, else the arrow keys would lose it after one step.
function saveSettings() {
  chrome.runtime.sendMessage({ type: "popup", action: "settings", byVideo: $("byVideo").checked,
    byVram: $("byVram").checked, threshold: Number($("threshold").value) }, (st) => render(chrome.runtime.lastError ? null : st));
}

$("byVideo").addEventListener("change", saveSettings);
$("byVram").addEventListener("change", saveSettings);
$("threshold").addEventListener("input", () => ($("pct").textContent = $("threshold").value));
$("threshold").addEventListener("change", saveSettings);
$("dgpu").addEventListener("click", () => send("dgpu"));
$("igpu").addEventListener("click", () => send("igpu"));
send("status");
