const $ = (id) => document.getElementById(id);

function render(st) {
  if (!st) { $("status").textContent = "Extension not responding"; return; }
  $("auto").checked = st.enabled;
  $("status").textContent = "Now: " + (st.pref === 2 ? "RTX GPU" : st.pref === 1 ? "integrated GPU" : "unknown");
  $("dgpu").classList.toggle("on", st.pref === 2);
  $("igpu").classList.toggle("on", st.pref === 1);
}

function send(action) {
  document.querySelectorAll("button, input").forEach((e) => (e.disabled = true));
  chrome.runtime.sendMessage({ type: "popup", action }, (st) => {
    document.querySelectorAll("button, input").forEach((e) => (e.disabled = false));
    render(chrome.runtime.lastError ? null : st);
  });
}

$("auto").addEventListener("change", () => send("toggle"));
$("dgpu").addEventListener("click", () => send("dgpu"));
$("igpu").addEventListener("click", () => send("igpu"));
send("status");
