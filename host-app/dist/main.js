// BWOC Monitor — frontend.
//
// Polls the Rust backend (which shells out to the `bwoc` CLI) on a timer
// and renders three panels: fleet health, agents, and sessions. All data
// is read-only; there are no mutating commands.

const { invoke } = window.__TAURI__.core;

const els = {
  workspace: document.getElementById("workspace"),
  apply: document.getElementById("apply"),
  autoRefresh: document.getElementById("autoRefresh"),
  interval: document.getElementById("interval"),
  refresh: document.getElementById("refresh"),
  status: document.getElementById("status"),
  statAgents: document.getElementById("statAgents"),
  statActive: document.getElementById("statActive"),
  statRunning: document.getElementById("statRunning"),
  statSessions: document.getElementById("statSessions"),
  statInbox: document.getElementById("statInbox"),
  fleetList: document.getElementById("fleetList"),
  fleetSummary: document.getElementById("fleetSummary"),
  agentsBody: document.getElementById("agentsBody"),
  agentsCount: document.getElementById("agentsCount"),
  sessionsBody: document.getElementById("sessionsBody"),
  sessionsCount: document.getElementById("sessionsCount"),
  lastUpdated: document.getElementById("lastUpdated"),
  error: document.getElementById("error"),
};

let timer = null;

function setStatus(state) {
  els.status.dataset.state = state;
  els.status.textContent = state;
}

function showError(msg) {
  els.error.textContent = msg ? `⚠ ${msg}` : "";
}

// Render a timestamp as a compact local string; "—" when absent. Accepts an
// ISO string or an epoch number (seconds or milliseconds) — `bwoc` emits
// either depending on version.
function fmtTime(ts) {
  if (ts === null || ts === undefined || ts === "") return "—";
  const d = (typeof ts === "number")
    ? new Date(ts < 1e12 ? ts * 1000 : ts)  // <1e12 ⇒ epoch seconds
    : new Date(ts);
  if (isNaN(d)) return String(ts);
  return d.toLocaleString([], {
    month: "short", day: "numeric",
    hour: "2-digit", minute: "2-digit",
  });
}

function td(text, cls) {
  const c = document.createElement("td");
  if (cls) c.className = cls;
  c.textContent = text;
  return c;
}

function pill(text, cls) {
  const span = document.createElement("span");
  span.className = `pill ${cls}`;
  span.textContent = text;
  const cell = document.createElement("td");
  cell.appendChild(span);
  return cell;
}

function renderFleet(report) {
  els.fleetSummary.textContent = report.summary || "";
  els.fleetList.replaceChildren();
  if (!report.signals.length) {
    const li = document.createElement("li");
    li.className = "muted";
    li.textContent = "No signals reported.";
    els.fleetList.appendChild(li);
    return;
  }
  for (const s of report.signals) {
    const li = document.createElement("li");
    li.className = `signal ${s.level}`;
    const badge = document.createElement("span");
    badge.className = `badge ${s.level}`;
    badge.textContent = s.level;
    const body = document.createElement("div");
    body.className = "signal-body";
    const title = document.createElement("div");
    title.className = "signal-title";
    title.textContent = s.title;
    const detail = document.createElement("div");
    detail.className = "signal-detail";
    detail.textContent = s.detail;
    body.append(title, detail);
    li.append(badge, body);
    els.fleetList.appendChild(li);
  }
}

function renderAgents(agents) {
  els.agentsCount.textContent = `(${agents.length})`;
  els.agentsBody.replaceChildren();
  if (!agents.length) {
    const tr = document.createElement("tr");
    tr.appendChild(td("No agents registered.", "muted"));
    tr.firstChild.colSpan = 6;
    els.agentsBody.appendChild(tr);
    return;
  }
  for (const a of agents) {
    const tr = document.createElement("tr");
    tr.append(
      td(a.id, "mono"),
      td(a.backend || "—"),
      pill(a.status || "?", `status-${a.status || "unknown"}`),
      pill(a.running ? "live" : "off", a.running ? "status-active" : "status-off"),
      td(String(a.inbox_count ?? 0), a.inbox_count ? "warn-num" : "muted"),
      td(fmtTime(a.incarnated), "muted"),
    );
    els.agentsBody.appendChild(tr);
  }
}

function renderSessions(sessions) {
  els.sessionsCount.textContent = `(${sessions.length})`;
  els.sessionsBody.replaceChildren();
  if (!sessions.length) {
    const tr = document.createElement("tr");
    tr.appendChild(td("No live sessions detected.", "muted"));
    tr.firstChild.colSpan = 6;
    els.sessionsBody.appendChild(tr);
    return;
  }
  for (const s of sessions) {
    const tr = document.createElement("tr");
    tr.append(
      td(s.agentId || "—", s.agentId ? "mono" : "muted"),
      pill(s.state || "?", `session-${s.state || "unknown"}`),
      td(s.pid != null ? String(s.pid) : "—", "mono"),
      td(s.source || "—", "muted"),
      td(s.tmux || "—", "mono"),
      td(fmtTime(s.startedAt), "muted"),
    );
    els.sessionsBody.appendChild(tr);
  }
}

async function refresh() {
  setStatus("loading");
  showError("");
  try {
    const [agents, sessions, fleet] = await Promise.all([
      invoke("list_agents"),
      invoke("list_sessions"),
      invoke("fleet_health"),
    ]);

    renderAgents(agents);
    renderSessions(sessions);
    renderFleet(fleet);

    const active = agents.filter((a) => a.status === "active").length;
    const running = agents.filter((a) => a.running).length;
    const inbox = agents.reduce((n, a) => n + (a.inbox_count || 0), 0);
    els.statAgents.textContent = agents.length;
    els.statActive.textContent = active;
    els.statRunning.textContent = running;
    els.statSessions.textContent = sessions.length;
    els.statInbox.textContent = inbox;

    els.lastUpdated.textContent = `updated ${new Date().toLocaleTimeString()}`;
    setStatus("ok");
    await autoPublish();
  } catch (e) {
    setStatus("error");
    showError(typeof e === "string" ? e : (e?.message ?? String(e)));
  }
}

function rescheduleTimer() {
  if (timer) {
    clearInterval(timer);
    timer = null;
  }
  if (els.autoRefresh.checked) {
    timer = setInterval(refresh, Number(els.interval.value));
  }
}

async function applyWorkspace() {
  try {
    await invoke("set_workspace", { path: els.workspace.value });
    await refresh();
  } catch (e) {
    showError(typeof e === "string" ? e : String(e));
  }
}

// Wire up.
els.refresh.addEventListener("click", refresh);
els.apply.addEventListener("click", applyWorkspace);
els.workspace.addEventListener("keydown", (e) => {
  if (e.key === "Enter") applyWorkspace();
});
els.autoRefresh.addEventListener("change", rescheduleTimer);
els.interval.addEventListener("change", rescheduleTimer);

// --- Publish: MQTT broker ---------------------------------------------------

const mqtt = {
  broker: document.getElementById("mqttBroker"),
  port: document.getElementById("mqttPort"),
  topic: document.getElementById("mqttTopic"),
  tls: document.getElementById("mqttTls"),
  user: document.getElementById("mqttUser"),
  pass: document.getElementById("mqttPass"),
  connect: document.getElementById("mqttConnect"),
  disconnect: document.getElementById("mqttDisconnect"),
  publishNow: document.getElementById("mqttPublishNow"),
  status: document.getElementById("mqttStatus"),
};

let mqttConnected = false;
let mqttStatusTimer = null;

function setMqtt(state, text) {
  mqtt.status.dataset.state = state;
  mqtt.status.textContent = text;
}

async function mqttConnect(silent = false) {
  const broker = mqtt.broker.value.trim();
  if (!broker) { if (!silent) showError("enter the MQTT broker host"); return; }
  setMqtt("busy", "connecting…");
  try {
    await invoke("mqtt_connect", {
      broker,
      port: Number(mqtt.port.value) || 1883,
      topic: mqtt.topic.value.trim() || "bwoc/fleet/snapshot",
      tls: mqtt.tls.checked,
      username: mqtt.user.value,
      password: mqtt.pass.value,
    });
    mqttConnected = true;
    setMqtt("busy", "online…");
    pollMqttStatus();
  } catch (e) {
    mqttConnected = false;
    setMqtt("error", "connect failed");
    if (!silent) showError(String(e));
  }
}

async function mqttDisconnect() {
  try { await invoke("mqtt_disconnect"); } catch (_) { /* ignore */ }
  mqttConnected = false;
  if (mqttStatusTimer) { clearInterval(mqttStatusTimer); mqttStatusTimer = null; }
  setMqtt("off", "disconnected");
}

// Mirror the backend status string into the pill while connected.
function pollMqttStatus() {
  if (mqttStatusTimer) clearInterval(mqttStatusTimer);
  mqttStatusTimer = setInterval(async () => {
    if (!mqttConnected) return;
    try {
      const st = await invoke("mqtt_status");
      if (st === "connected") setMqtt("connected", "connected");
      else if (st.startsWith("error")) setMqtt("error", st);
      else setMqtt("busy", st);
    } catch (_) { /* ignore */ }
  }, 2000);
}

let mqttPublishing = false;
async function mqttPublish() {
  if (mqttPublishing) return false;
  mqttPublishing = true;
  try {
    const bytes = await invoke("mqtt_publish");
    setMqtt("connected", `published ${bytes}B`);
    return true;
  } catch (e) {
    setMqtt("error", "publish failed");
    showError(String(e));
    return false;
  } finally {
    mqttPublishing = false;
  }
}

// --- Publish: transport switch + auto-publish -------------------------------

const autoPublishEl = document.getElementById("autoPublish");

function currentTransport() {
  const r = document.querySelector('input[name="transport"]:checked');
  return r ? r.value : "mqtt";
}

function applyTransport() {
  const t = currentTransport();
  for (const el of document.querySelectorAll("[data-transport]")) {
    el.hidden = el.dataset.transport !== t;
  }
}

// Called at the end of refresh() when auto-publish is on: route to whichever
// transport is active and configured (MQTT if connected, else WS if a host
// is set). Mirrors the old wsPushToDevice() tail.
async function autoPublish() {
  if (!autoPublishEl.checked) return;
  const t = currentTransport();
  if (t === "mqtt") {
    if (mqttConnected) await mqttPublish();
  } else if (wsui.wsHost.value.trim()) {
    await wsPushToDevice();
  }
}

for (const r of document.querySelectorAll('input[name="transport"]')) {
  r.addEventListener("change", applyTransport);
}
applyTransport();

mqtt.connect.addEventListener("click", () => mqttConnect());
mqtt.disconnect.addEventListener("click", mqttDisconnect);
mqtt.publishNow.addEventListener("click", mqttPublish);

// --- Publish: WS-direct push ------------------------------------------------

const wsui = {
  wsHost: document.getElementById("wsHost"),
  wsPush: document.getElementById("wsPush"),
  status: document.getElementById("wsStatus"),
};

function setWs(state, text) {
  wsui.status.dataset.state = state;
  wsui.status.textContent = text;
}

let pushing = false;
async function wsPushToDevice() {
  const host = wsui.wsHost.value.trim();
  if (!host) { showError("enter the device IP (see its screen: ws://<ip>:81)"); return; }
  if (pushing) return;
  pushing = true;
  setWs("busy", "ws push…");
  try {
    const bytes = await invoke("ws_push", { host });
    setWs("connected", `WS pushed ${bytes}B`);
  } catch (e) {
    setWs("error", "WS push failed");
    showError(String(e));
  } finally {
    pushing = false;
  }
}

wsui.wsPush.addEventListener("click", wsPushToDevice);

// --- Provision: USB serial — configure the device's Wi-Fi over the cable ----

const usb = {
  list: document.getElementById("usbList"),
  refresh: document.getElementById("usbRefresh"),
  connect: document.getElementById("usbConnect"),
  disconnect: document.getElementById("usbDisconnect"),
  status: document.getElementById("usbStatus"),
  wifiScan: document.getElementById("usbWifiScan"),
  wifiList: document.getElementById("usbWifiList"),
  wifiPass: document.getElementById("usbWifiPass"),
  wifiConfig: document.getElementById("usbWifiConfig"),
};

function setUsb(state, text) {
  usb.status.dataset.state = state;
  usb.status.textContent = text;
}

async function listUsbPorts() {
  setUsb("busy", "listing…");
  try {
    const ports = await invoke("usb_list_ports");
    usb.list.replaceChildren();
    if (!ports.length) {
      usb.list.appendChild(new Option("— no USB serial devices —", ""));
      setUsb("off", "none found");
      return;
    }
    if (ports.length > 1) usb.list.appendChild(new Option("— pick port —", ""));
    for (const p of ports) usb.list.appendChild(new Option(p.label, p.port));
    if (ports.length === 1) usb.list.value = ports[0].port;  // auto-select the only device
    setUsb("off", `found ${ports.length}`);
  } catch (e) {
    setUsb("error", "list failed");
    showError(String(e));
  }
}

async function usbConnect() {
  const port = usb.list.value;
  if (!port) { showError("pick a serial port first"); return; }
  setUsb("busy", "connecting…");  // opening resets the device (~2.5 s)
  try {
    await invoke("usb_connect", { port });
    setUsb("connected", "connected");
  } catch (e) {
    setUsb("error", "connect failed");
    showError(String(e));
  }
}

async function usbDisconnect() {
  try { await invoke("usb_disconnect"); } catch (_) { /* ignore */ }
  setUsb("off", "disconnected");
}

async function usbScanWifi() {
  setUsb("busy", "wi-fi scan…");
  try {
    const nets = await invoke("usb_wifi_scan");
    usb.wifiList.replaceChildren();
    if (!nets.length) {
      usb.wifiList.appendChild(new Option("— none —", ""));
    } else {
      usb.wifiList.appendChild(new Option("— pick network —", ""));
      for (const n of nets) usb.wifiList.appendChild(new Option(`${n.ssid}  (${n.rssi} dBm)`, n.ssid));
    }
    setUsb("connected", `wi-fi: ${nets.length} found`);
  } catch (e) {
    setUsb("error", "wi-fi scan failed");
    showError(String(e));
  }
}

async function usbConfigWifi() {
  const ssid = usb.wifiList.value;
  if (!ssid) { showError("pick a Wi-Fi network first"); return; }
  setUsb("busy", "joining…");
  try {
    // The backend runs the full set-wifi sequence + status polling and
    // returns the final status string (e.g. "connected:192.168.1.42").
    const st = await invoke("usb_set_wifi", { ssid, password: usb.wifiPass.value });
    usb.wifiPass.value = "";
    if (st.startsWith("connected:")) {
      const ip = st.slice("connected:".length).trim();
      wsui.wsHost.value = ip;           // auto-fill the WS push target
      setUsb("connected", `joined ${ip}`);
    } else if (st.startsWith("failed")) {
      setUsb("error", st);
      showError(st);
    } else {
      setUsb("busy", st || "join timed out");
    }
  } catch (e) {
    setUsb("error", "set wi-fi failed");
    showError(String(e));
  }
}

usb.refresh.addEventListener("click", listUsbPorts);
usb.connect.addEventListener("click", usbConnect);
usb.disconnect.addEventListener("click", usbDisconnect);
usb.wifiScan.addEventListener("click", usbScanWifi);
usb.wifiConfig.addEventListener("click", usbConfigWifi);

// --- Tabs: Monitor ⇄ Settings -----------------------------------------------

const tabs = document.querySelectorAll(".tab");
const views = document.querySelectorAll(".view");
function showTab(name) {
  for (const t of tabs) t.classList.toggle("active", t.dataset.tab === name);
  for (const v of views) v.hidden = v.dataset.view !== name;
}
for (const t of tabs) t.addEventListener("click", () => showTab(t.dataset.tab));

// --- Config memory: persist settings across restarts (localStorage) ---------
// Passwords are deliberately NOT stored.

const STORE_KEY = "bwoc-monitor-cfg";
const CFG_FIELDS = ["workspace", "interval", "mqttBroker", "mqttPort", "mqttTopic", "mqttUser", "wsHost"];
const CFG_CHECKS = ["autoRefresh", "autoPublish", "mqttTls"];

function saveCfg() {
  const cfg = {};
  for (const id of CFG_FIELDS) { const el = document.getElementById(id); if (el) cfg[id] = el.value; }
  for (const id of CFG_CHECKS) { const el = document.getElementById(id); if (el) cfg[id] = el.checked; }
  const tr = document.querySelector('input[name="transport"]:checked');
  if (tr) cfg.transport = tr.value;
  try { localStorage.setItem(STORE_KEY, JSON.stringify(cfg)); } catch (_) {}
}

function loadCfg() {
  let cfg = {};
  try { cfg = JSON.parse(localStorage.getItem(STORE_KEY) || "{}"); } catch (_) {}
  for (const id of CFG_FIELDS) { if (cfg[id] != null) { const el = document.getElementById(id); if (el) el.value = cfg[id]; } }
  for (const id of CFG_CHECKS) { if (cfg[id] != null) { const el = document.getElementById(id); if (el) el.checked = cfg[id]; } }
  if (cfg.transport) {
    const r = document.querySelector(`input[name="transport"][value="${cfg.transport}"]`);
    if (r) r.checked = true;
  }
  return cfg;
}

// Save whenever any persisted control changes.
for (const id of [...CFG_FIELDS, ...CFG_CHECKS]) {
  const el = document.getElementById(id);
  if (el) el.addEventListener("change", saveCfg);
}
for (const r of document.querySelectorAll('input[name="transport"]')) {
  r.addEventListener("change", saveCfg);
}

// Boot: restore saved config, set the workspace, first refresh, start timer.
(async () => {
  const cfg = loadCfg();
  applyTransport();              // reflect the restored transport choice
  rescheduleTimer();             // honour the restored auto/interval
  try {
    if (cfg.workspace && cfg.workspace.trim()) {
      await invoke("set_workspace", { path: cfg.workspace });
    } else {
      els.workspace.value = await invoke("get_workspace");
    }
  } catch (_) {
    /* leave placeholder */
  }
  await refresh();
  listUsbPorts().catch(() => {});  // populate the USB port dropdown on open

  // Auto-connect MQTT if a broker was saved and MQTT is the active transport,
  // so auto-publish resumes on launch without a manual Connect. (A broker that
  // needs a password — not persisted — will surface an error; reconnect by hand.)
  if (cfg.transport === "mqtt" && mqtt.broker.value.trim()) {
    mqttConnect(true).catch(() => {});  // silent: don't nag if the broker is down
  }
})();
