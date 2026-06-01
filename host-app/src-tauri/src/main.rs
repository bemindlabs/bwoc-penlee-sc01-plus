// BWOC Monitor — Tauri 2 macOS host app.
//
// A read-only monitoring dashboard for a BWOC framework workspace. Every
// data source is the `bwoc` CLI invoked as a child process with `--json`
// where available; we never touch the workspace files directly, so the
// CLI stays the single source of truth. The workspace root is held in
// shared state and passed as `--workspace <path>` to each call.

#![cfg_attr(not(debug_assertions), windows_subsystem = "windows")]

use std::sync::Arc;
use std::time::Duration;

use futures_util::SinkExt;
use tokio_tungstenite::tungstenite::Message;
use rumqttc::{AsyncClient, MqttOptions, QoS, Transport, Event, Packet};
use serde::{Deserialize, Serialize};
use tauri::{Manager as TauriManager, State};
use tokio::process::Command;
use tokio::sync::Mutex;

// MQTT topics — the LWT topic is fixed so the broker/device always knows
// where to look for liveness; the snapshot topic is user-configurable.
const MQTT_LWT_TOPIC: &str = "bwoc/host/lwt";


#[derive(Default)]
struct AppState {
    // Workspace root passed to every `bwoc --workspace <path>` call.
    workspace: Mutex<String>,
    // MQTT: the connected client, the snapshot topic, the event-loop task
    // handle (aborted on disconnect), and a status string the event loop
    // keeps fresh ("connected" / "disconnected" / last error).
    mqtt_client: Mutex<Option<AsyncClient>>,
    mqtt_topic: Mutex<String>,
    mqtt_task: Mutex<Option<tokio::task::JoinHandle<()>>>,
    mqtt_status: Mutex<String>,
    // USB serial: the open device console port, held across commands. The
    // serialport API is blocking, so this is a std Mutex (not tokio) and all
    // I/O runs inside spawn_blocking. Opening the port resets the ESP32-S3
    // (USB-CDC auto-reset), so we open once and reuse it for every command.
    serial: std::sync::Mutex<Option<Box<dyn serialport::SerialPort>>>,
}

fn default_workspace() -> String {
    let home = std::env::var("HOME").unwrap_or_default();
    std::env::var("BWOC_WORKSPACE").unwrap_or_else(|_| format!("{home}/workspaces/bwoc"))
}

impl AppState {
    fn new() -> Self {
        AppState {
            workspace: Mutex::new(default_workspace()),
            mqtt_status: Mutex::new("disconnected".to_string()),
            ..Default::default()
        }
    }
}

// --- bwoc list --json -------------------------------------------------------

#[derive(Serialize, Deserialize, Clone, Default)]
struct Agent {
    #[serde(default)]
    id: String,
    #[serde(default)]
    backend: String,
    #[serde(default)]
    status: String,
    #[serde(default)]
    running: bool,
    #[serde(default)]
    inbox_count: u64,
    #[serde(default)]
    incarnated: Option<String>,
    #[serde(default)]
    path: Option<String>,
    #[serde(default)]
    uptime_seconds: Option<u64>,
}

#[derive(Deserialize)]
struct AgentList {
    #[serde(default)]
    agents: Vec<Agent>,
}

// --- bwoc sessions --json ---------------------------------------------------

#[derive(Serialize, Deserialize, Clone, Default)]
struct Session {
    #[serde(rename = "agentId", default)]
    agent_id: Option<String>,
    #[serde(default)]
    backend: Option<String>,
    #[serde(default)]
    state: String,
    #[serde(default)]
    source: Option<String>,
    #[serde(default)]
    pid: Option<u32>,
    #[serde(default)]
    tmux: Option<String>,
    // Timestamps vary across `bwoc` versions — ISO string ("2026-…Z") or an
    // epoch integer. Accept either (Value) so a schema tweak never breaks the
    // whole sessions parse; the frontend's fmtTime() handles both shapes.
    #[serde(rename = "startedAt", default)]
    started_at: Option<serde_json::Value>,
    #[serde(rename = "lastActivity", default)]
    last_activity: Option<serde_json::Value>,
}

#[derive(Deserialize)]
struct SessionList {
    #[serde(default)]
    sessions: Vec<Session>,
}

// --- bwoc fleet health (text) -----------------------------------------------

#[derive(Serialize, Clone)]
struct FleetSignal {
    // "ok" | "warn" | "info" — drives the badge color in the UI.
    level: String,
    title: String,
    detail: String,
}

#[derive(Serialize, Clone, Default)]
struct FleetReport {
    signals: Vec<FleetSignal>,
    summary: String,
}

// Run `bwoc <args...> --workspace <ws>` and return stdout, mapping any
// spawn failure or non-zero exit into a human-readable Err for the UI.
async fn run_bwoc(workspace: &str, args: &[&str]) -> Result<String, String> {
    let out = Command::new("bwoc")
        .args(args)
        .arg("--workspace")
        .arg(workspace)
        .output()
        .await
        .map_err(|e| format!("spawn bwoc: {e} (is `bwoc` on PATH?)"))?;
    if !out.status.success() {
        let stderr = String::from_utf8_lossy(&out.stderr);
        let code = out.status.code().unwrap_or(-1);
        return Err(format!("bwoc {} exited {code}: {}", args.join(" "), stderr.trim()));
    }
    Ok(String::from_utf8_lossy(&out.stdout).into_owned())
}

#[tauri::command]
async fn get_workspace(state: State<'_, Arc<AppState>>) -> Result<String, String> {
    Ok(state.workspace.lock().await.clone())
}

#[tauri::command]
async fn set_workspace(path: String, state: State<'_, Arc<AppState>>) -> Result<(), String> {
    let trimmed = path.trim();
    if trimmed.is_empty() {
        return Err("workspace path is empty".into());
    }
    *state.workspace.lock().await = trimmed.to_string();
    Ok(())
}

#[tauri::command]
async fn list_agents(state: State<'_, Arc<AppState>>) -> Result<Vec<Agent>, String> {
    let ws = state.workspace.lock().await.clone();
    let json = run_bwoc(&ws, &["list", "--json"]).await?;
    let parsed: AgentList = serde_json::from_str(&json).map_err(|e| format!("parse list: {e}"))?;
    Ok(parsed.agents)
}

#[tauri::command]
async fn list_sessions(state: State<'_, Arc<AppState>>) -> Result<Vec<Session>, String> {
    let ws = state.workspace.lock().await.clone();
    let json = run_bwoc(&ws, &["sessions", "--json"]).await?;
    let parsed: SessionList =
        serde_json::from_str(&json).map_err(|e| format!("parse sessions: {e}"))?;
    Ok(parsed.sessions)
}

// `bwoc fleet health` is human-readable only (no --json in v1). Parse its
// block structure: each signal opens with a "[ok ]/[warn]/[info]" marker
// line, followed by indented detail lines, and the report closes with a
// "N ok · N warn · N info" summary.
#[tauri::command]
async fn fleet_health(state: State<'_, Arc<AppState>>) -> Result<FleetReport, String> {
    let ws = state.workspace.lock().await.clone();
    let text = run_bwoc(&ws, &["fleet", "health"]).await?;
    Ok(parse_fleet_health(&text))
}

fn parse_fleet_health(text: &str) -> FleetReport {
    let mut report = FleetReport::default();
    let mut current: Option<FleetSignal> = None;

    let level_of = |line: &str| -> Option<&'static str> {
        if line.contains("[ok") {
            Some("ok")
        } else if line.contains("[warn") {
            Some("warn")
        } else if line.contains("[info") {
            Some("info")
        } else {
            None
        }
    };

    for raw in text.lines() {
        let line = raw.trim();
        if line.is_empty() || line.starts_with("===") || line.starts_with("BWOC Fleet") {
            continue;
        }
        // Summary line, e.g. "3 ok · 0 warn · 4 info  (exit 0 ...)".
        if line.contains(" ok ·") || line.contains(" ok·") {
            report.summary = line.to_string();
            continue;
        }
        if let Some(level) = level_of(line) {
            if let Some(sig) = current.take() {
                report.signals.push(sig);
            }
            // Title is everything after the "]" marker; strip the leading
            // "N. " ordinal if present.
            let after = line.splitn(2, ']').nth(1).unwrap_or(line).trim();
            let title = after
                .splitn(2, ". ")
                .nth(1)
                .map(|s| s.to_string())
                .unwrap_or_else(|| after.to_string());
            current = Some(FleetSignal {
                level: level.to_string(),
                title,
                detail: String::new(),
            });
        } else if let Some(sig) = current.as_mut() {
            // Indented continuation -> append to the open signal's detail.
            if !sig.detail.is_empty() {
                sig.detail.push(' ');
            }
            sig.detail.push_str(line);
        }
    }
    if let Some(sig) = current.take() {
        report.signals.push(sig);
    }
    report
}

// --- shared fleet schema (mirrors the device firmware WS :81 / BLE ingest) --
// The canonical BWOC fleet payload. The desktop app, the device firmware
// (include/fleet.h), and tools/bwoc-push.py all agree on this shape, so any
// of them can produce or consume it interchangeably.

#[derive(Serialize, Clone, Default)]
struct FleetCounts {
    agents: u32,
    active: u32,
    running: u32,
    sessions: u32,
    inbox: u64,
}

#[derive(Serialize, Clone)]
struct DeviceSignal {
    level: String,   // "ok" | "warn" | "info"
    title: String,
}

#[derive(Serialize, Clone)]
struct SnapshotAgent {
    id: String,
    status: String,
    running: bool,
    inbox: u64,
}

#[derive(Serialize, Clone, Default)]
struct FleetSnapshot {
    summary: String,
    counts: FleetCounts,
    signals: Vec<DeviceSignal>,
    agents: Vec<SnapshotAgent>,
}

// Compose the device-compatible snapshot from the three bwoc commands —
// the same JSON shape the BWOC Monitor device ingests over BLE.
#[tauri::command]
async fn fleet_snapshot(state: State<'_, Arc<AppState>>) -> Result<FleetSnapshot, String> {
    let ws = state.workspace.lock().await.clone();
    build_snapshot(&ws).await
}

async fn build_snapshot(ws: &str) -> Result<FleetSnapshot, String> {
    let agents: AgentList = serde_json::from_str(&run_bwoc(ws, &["list", "--json"]).await?)
        .map_err(|e| format!("parse list: {e}"))?;
    let sessions: SessionList =
        serde_json::from_str(&run_bwoc(ws, &["sessions", "--json"]).await?)
            .map_err(|e| format!("parse sessions: {e}"))?;
    let report = parse_fleet_health(&run_bwoc(ws, &["fleet", "health"]).await?);

    let snap_agents: Vec<SnapshotAgent> = agents
        .agents
        .iter()
        .map(|a| SnapshotAgent {
            id: a.id.clone(),
            status: a.status.clone(),
            running: a.running,
            inbox: a.inbox_count,
        })
        .collect();

    let counts = FleetCounts {
        agents: snap_agents.len() as u32,
        active: snap_agents.iter().filter(|a| a.status == "active").count() as u32,
        running: snap_agents.iter().filter(|a| a.running).count() as u32,
        sessions: sessions.sessions.len() as u32,
        inbox: snap_agents.iter().map(|a| a.inbox).sum(),
    };

    // The device font is ASCII; drop the Pali parenthetical so titles match
    // the firmware renderer and tools/bwoc-push.py.
    let signals = report
        .signals
        .iter()
        .map(|s| DeviceSignal {
            level: s.level.clone(),
            title: s.title.split(" (").next().unwrap_or(&s.title).trim().to_string(),
        })
        .collect();

    Ok(FleetSnapshot { summary: report.summary, counts, signals, agents: snap_agents })
}

// --- shared Wi-Fi-scan result (used by the USB provisioning commands) -------

#[derive(Serialize, Clone)]
struct WifiNet {
    ssid: String,
    rssi: i32,
}

// Push a fresh snapshot to the device's LAN WebSocket server. `host` is
// an IP or host[:port] — defaults to port 81 (WS_PORT in the firmware).
// Returns the payload byte count.
#[tauri::command]
async fn ws_push(host: String, state: State<'_, Arc<AppState>>) -> Result<usize, String> {
    let ws = state.workspace.lock().await.clone();
    let json = serde_json::to_string(&build_snapshot(&ws).await?).map_err(|e| e.to_string())?;

    let host = host.trim();
    if host.is_empty() {
        return Err("device host/IP is empty".into());
    }
    let url = if host.contains(':') {
        format!("ws://{host}")
    } else {
        format!("ws://{host}:81")
    };

    let (mut stream, _) = tokio_tungstenite::connect_async(&url)
        .await
        .map_err(|e| format!("connect {url}: {e}"))?;
    let n = json.len();
    stream
        .send(Message::Text(json))
        .await
        .map_err(|e| format!("send: {e}"))?;
    let _ = stream.close(None).await;
    Ok(n)
}

// --- MQTT publishing (broker transport, mirrors the firmware subscriber) ----
// The device firmware subscribes to the snapshot topic on a broker; this app
// is the publisher. Snapshots are published *retained* so a device that
// connects after us immediately gets the latest fleet state. We also keep a
// retained Last-Will on bwoc/host/lwt: "online" on connect, "offline" on a
// clean disconnect or an unexpected drop (broker fires the will).

// (Re)connect to the broker. Replaces any existing client/task, sets the
// LWT, publishes "online" (retained), and spawns a task that drives the
// rumqttc event loop forever — that loop is what actually flushes publishes
// and performs reconnects, and it updates the shared status string.
#[tauri::command]
async fn mqtt_connect(
    broker: String,
    port: u16,
    topic: String,
    tls: bool,
    username: String,
    password: String,
    state: State<'_, Arc<AppState>>,
) -> Result<(), String> {
    let broker = broker.trim();
    if broker.is_empty() {
        return Err("broker host is empty".into());
    }
    let topic = {
        let t = topic.trim();
        if t.is_empty() { "bwoc/fleet/snapshot".to_string() } else { t.to_string() }
    };

    // Tear down any previous connection first.
    if let Some(task) = state.mqtt_task.lock().await.take() {
        task.abort();
    }
    state.mqtt_client.lock().await.take();

    // Unique-ish client id so reconnects don't clash on the broker.
    let client_id = format!("bwoc-host-{}", std::process::id());
    let mut opts = MqttOptions::new(client_id, broker, port);
    opts.set_keep_alive(Duration::from_secs(15));
    if tls {
        opts.set_transport(Transport::tls_with_default_config());
    }
    if !username.trim().is_empty() {
        opts.set_credentials(username, password);
    }
    // Retained Last-Will: if we drop unexpectedly, the broker marks us offline.
    opts.set_last_will(rumqttc::LastWill::new(
        MQTT_LWT_TOPIC,
        "offline",
        QoS::AtLeastOnce,
        true,
    ));

    let (client, mut eventloop) = AsyncClient::new(opts, 16);

    // Announce liveness, retained, so late subscribers see "online".
    client
        .publish(MQTT_LWT_TOPIC, QoS::AtLeastOnce, true, "online")
        .await
        .map_err(|e| format!("publish online: {e}"))?;

    *state.mqtt_topic.lock().await = topic;
    *state.mqtt_status.lock().await = "connecting".to_string();

    // Drive the event loop. ConnAck -> connected; any error -> record it and
    // back off briefly before rumqttc retries on the next poll.
    let status = Arc::clone(state.inner());
    let task = tokio::spawn(async move {
        loop {
            match eventloop.poll().await {
                Ok(Event::Incoming(Packet::ConnAck(_))) => {
                    *status.mqtt_status.lock().await = "connected".to_string();
                }
                Ok(_) => {}
                Err(e) => {
                    *status.mqtt_status.lock().await = format!("error: {e}");
                    tokio::time::sleep(Duration::from_secs(2)).await;
                }
            }
        }
    });

    *state.mqtt_client.lock().await = Some(client);
    *state.mqtt_task.lock().await = Some(task);
    Ok(())
}

// Build the canonical snapshot and publish it retained (QoS AtLeastOnce) to
// the stored topic. Returns the payload byte length, like ws_push.
#[tauri::command]
async fn mqtt_publish(state: State<'_, Arc<AppState>>) -> Result<usize, String> {
    let client = state
        .mqtt_client
        .lock()
        .await
        .clone()
        .ok_or("MQTT not connected")?;
    let topic = state.mqtt_topic.lock().await.clone();

    let ws = state.workspace.lock().await.clone();
    let json = serde_json::to_string(&build_snapshot(&ws).await?).map_err(|e| e.to_string())?;
    let n = json.len();

    client
        .publish(topic, QoS::AtLeastOnce, true, json.into_bytes())
        .await
        .map_err(|e| format!("publish: {e}"))?;
    Ok(n)
}

// Clean disconnect: publish "offline" (retained) to the LWT topic, then drop
// the client and abort the event-loop task.
#[tauri::command]
async fn mqtt_disconnect(state: State<'_, Arc<AppState>>) -> Result<(), String> {
    if let Some(client) = state.mqtt_client.lock().await.take() {
        let _ = client
            .publish(MQTT_LWT_TOPIC, QoS::AtLeastOnce, true, "offline")
            .await;
        // Give the event loop a moment to flush the offline publish.
        tokio::time::sleep(Duration::from_millis(150)).await;
        let _ = client.disconnect().await;
    }
    if let Some(task) = state.mqtt_task.lock().await.take() {
        task.abort();
    }
    *state.mqtt_status.lock().await = "disconnected".to_string();
    Ok(())
}

// Current MQTT status string maintained by the event-loop task.
#[tauri::command]
async fn mqtt_status(state: State<'_, Arc<AppState>>) -> Result<String, String> {
    Ok(state.mqtt_status.lock().await.clone())
}

// --- USB serial Wi-Fi provisioning (mirrors tools/bwoc-push.py UsbLink) -----
// The device firmware exposes a newline-delimited console on its USB-CDC port
// (115200 8N1). It prints "<<READY …" on boot, replies to commands with "<<"
// lines, emits async "!!" events, and dumps plain "[tag]" debug logs we ignore.
// Opening the port resets the ESP32-S3 (USB-CDC auto-reset), so usb_connect
// opens once and we keep the port in AppState across commands — never reopen
// per command, which would reboot the device each time.

// Write a full line (command + '\n') to the port, looping until every byte is
// out (mirrors UsbLink._write_all: a short write would truncate the command).
fn write_line(port: &mut Box<dyn serialport::SerialPort>, line: &str) -> Result<(), String> {
    let mut buf = line.as_bytes().to_vec();
    buf.push(b'\n');
    let mut off = 0;
    while off < buf.len() {
        match port.write(&buf[off..]) {
            Ok(0) => return Err("serial write returned 0".to_string()),
            Ok(n) => off += n,
            Err(ref e) if e.kind() == std::io::ErrorKind::TimedOut => continue,
            Err(e) => return Err(format!("serial write: {e}")),
        }
    }
    let _ = port.flush();
    Ok(())
}

// Read device lines for up to `timeout`, accumulating bytes and splitting on
// '\n'. Only protocol lines (prefixed "<<" or "!!") are yielded; plain debug
// "[tag]" lines are dropped. Returns once `stop` matches a yielded line or the
// timeout elapses. Mirrors UsbLink._lines + the prefix filter in .command().
fn read_lines<F: Fn(&str) -> bool>(
    port: &mut Box<dyn serialport::SerialPort>,
    timeout: Duration,
    stop: F,
) -> Vec<String> {
    let deadline = std::time::Instant::now() + timeout;
    let mut acc: Vec<u8> = Vec::new();
    let mut buf = [0u8; 4096];
    let mut out: Vec<String> = Vec::new();
    while std::time::Instant::now() < deadline {
        match port.read(&mut buf) {
            Ok(0) => {}
            Ok(n) => acc.extend_from_slice(&buf[..n]),
            Err(ref e) if e.kind() == std::io::ErrorKind::TimedOut => {}
            Err(ref e) if e.kind() == std::io::ErrorKind::Interrupted => continue,
            Err(_) => break,
        }
        // Split out any complete lines.
        while let Some(pos) = acc.iter().position(|&b| b == b'\n') {
            let raw: Vec<u8> = acc.drain(..=pos).collect();
            let line = String::from_utf8_lossy(&raw[..raw.len().saturating_sub(1)])
                .trim_matches(|c| c == '\r' || c == '\n')
                .to_string();
            if line.starts_with("<<") || line.starts_with("!!") {
                let matched = stop(&line);
                out.push(line);
                if matched {
                    return out;
                }
            }
        }
    }
    out
}

// Drain (and discard) any buffered/late output so the next command reads only
// its own replies. Mirrors UsbLink._drain.
fn drain_serial(port: &mut Box<dyn serialport::SerialPort>) {
    let _ = read_lines(port, Duration::from_millis(120), |_| false);
}

// Send one command, then collect protocol lines until one starts with any of
// `want` (or the timeout elapses). Returns all collected lines.
fn usb_command(
    port: &mut Box<dyn serialport::SerialPort>,
    line: &str,
    want: &[&str],
    timeout: Duration,
) -> Result<Vec<String>, String> {
    drain_serial(port);
    write_line(port, line)?;
    let wants: Vec<String> = want.iter().map(|s| s.to_string()).collect();
    Ok(read_lines(port, timeout, |l| {
        wants.iter().any(|w| l.starts_with(w.as_str()))
    }))
}

#[derive(Serialize, Clone)]
struct UsbPortEntry {
    port: String,   // the /dev path to open
    label: String,  // friendly name for the dropdown
}

// List USB serial devices for the dropdown — only real USB ports, only the
// cu.* node (macOS pairs each device as cu.* + tty.*), with a friendly label.
#[tauri::command]
async fn usb_list_ports() -> Result<Vec<UsbPortEntry>, String> {
    tauri::async_runtime::spawn_blocking(|| {
        let ports = serialport::available_ports().map_err(|e| format!("list ports: {e}"))?;
        let mut out: Vec<UsbPortEntry> = Vec::new();
        for p in &ports {
            // Use cu.* for talking; skip the tty.* twin and non-USB ports
            // (debug-console, the Bluetooth serial port, paired speakers).
            if p.port_name.contains("/tty.") {
                continue;
            }
            if let serialport::SerialPortType::UsbPort(info) = &p.port_type {
                let base = p.port_name.rsplit('/').next().unwrap_or(&p.port_name);
                let label = match info.product.clone().or_else(|| info.manufacturer.clone()) {
                    Some(d) if !d.is_empty() => format!("{base} — {d}"),
                    _ => base.to_string(),
                };
                out.push(UsbPortEntry { port: p.port_name.clone(), label });
            }
        }
        // Fallback: some adapters report Unknown — offer every cu.* so the
        // list is never empty when a device is actually attached.
        if out.is_empty() {
            for p in &ports {
                if p.port_name.contains("/cu.") {
                    let base = p.port_name.rsplit('/').next().unwrap_or(&p.port_name);
                    out.push(UsbPortEntry { port: p.port_name.clone(), label: base.to_string() });
                }
            }
        }
        Ok(out)
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

// Open the device console at 115200 8N1 and stash it in state. Opening resets
// the ESP32-S3, so we wait ~2.5 s for it to reboot, then drain the boot banner
// so the first real command reads clean.
#[tauri::command]
async fn usb_connect(port: String, state: State<'_, Arc<AppState>>) -> Result<(), String> {
    let port = port.trim().to_string();
    if port.is_empty() {
        return Err("serial port is empty".into());
    }
    let app = Arc::clone(state.inner());
    tauri::async_runtime::spawn_blocking(move || {
        let opened = serialport::new(&port, 115_200)
            .data_bits(serialport::DataBits::Eight)
            .parity(serialport::Parity::None)
            .stop_bits(serialport::StopBits::One)
            .flow_control(serialport::FlowControl::None)
            .timeout(Duration::from_millis(300))
            .open()
            .map_err(|e| format!("open {port}: {e}"))?;
        let mut guard = app.serial.lock().map_err(|_| "serial lock poisoned")?;
        *guard = Some(opened);
        // Let the device reboot (USB-CDC auto-reset on open), then drain the
        // boot output (the "<<READY …" banner and any debug logs).
        if let Some(p) = guard.as_mut() {
            std::thread::sleep(Duration::from_millis(2500));
            let _ = read_lines(p, Duration::from_millis(400), |_| false);
        }
        Ok::<(), String>(())
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

// Drop the stored port (closes it). Safe to call when nothing is open.
#[tauri::command]
async fn usb_disconnect(state: State<'_, Arc<AppState>>) -> Result<(), String> {
    let app = Arc::clone(state.inner());
    tauri::async_runtime::spawn_blocking(move || {
        if let Ok(mut guard) = app.serial.lock() {
            guard.take();
        }
        Ok::<(), String>(())
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

// Trigger an async Wi-Fi scan (WIFI SCAN), wait for it to complete, then pull
// the results (WIFI SCANRESULT -> <<SCAN … <<NET ssid\trssi … <<END) and parse
// them into the shared WifiNet shape, sorted by RSSI desc.
#[tauri::command]
async fn usb_wifi_scan(state: State<'_, Arc<AppState>>) -> Result<Vec<WifiNet>, String> {
    let app = Arc::clone(state.inner());
    tauri::async_runtime::spawn_blocking(move || {
        let mut guard = app.serial.lock().map_err(|_| "serial lock poisoned")?;
        let port = guard.as_mut().ok_or("USB not connected")?;

        usb_command(port, "WIFI SCAN", &["<<OK", "<<ERR"], Duration::from_secs(2))?;
        std::thread::sleep(Duration::from_millis(4500));
        let lines = usb_command(port, "WIFI SCANRESULT", &["<<END"], Duration::from_secs(5))?;

        let mut nets: Vec<WifiNet> = lines
            .iter()
            .filter_map(|l| {
                let body = l.strip_prefix("<<NET ")?.trim();
                let mut parts = body.split('\t');
                let ssid = parts.next()?.trim().to_string();
                if ssid.is_empty() {
                    return None;
                }
                let rssi = parts.next().and_then(|s| s.trim().parse().ok()).unwrap_or(-100);
                Some(WifiNet { ssid, rssi })
            })
            .collect();
        nets.sort_by_key(|n| -n.rssi);
        Ok::<Vec<WifiNet>, String>(nets)
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

// Run the set-wifi sequence (WIFI SSID -> WIFI PASS -> WIFI APPLY 1), then poll
// WIFI STATUS up to ~18 s until it reports connected:<ip> or failed. Returns the
// final status payload string (e.g. "connected:192.168.1.42").
#[tauri::command]
async fn usb_set_wifi(
    ssid: String,
    password: String,
    state: State<'_, Arc<AppState>>,
) -> Result<String, String> {
    if ssid.trim().is_empty() {
        return Err("SSID is empty".into());
    }
    let app = Arc::clone(state.inner());
    tauri::async_runtime::spawn_blocking(move || {
        let mut guard = app.serial.lock().map_err(|_| "serial lock poisoned")?;
        let port = guard.as_mut().ok_or("USB not connected")?;

        usb_command(port, &format!("WIFI SSID {ssid}"), &["<<OK", "<<ERR"], Duration::from_secs(3))?;
        usb_command(port, &format!("WIFI PASS {password}"), &["<<OK", "<<ERR"], Duration::from_secs(3))?;
        usb_command(port, "WIFI APPLY 1", &["<<OK", "<<ERR"], Duration::from_secs(3))?;

        // Poll status until the device joins or fails (~18 s budget).
        let mut last = String::new();
        for _ in 0..12 {
            std::thread::sleep(Duration::from_millis(1500));
            let lines = usb_command(port, "WIFI STATUS", &["<<WIFI"], Duration::from_secs(2))?;
            if let Some(payload) = lines
                .iter()
                .rev()
                .find_map(|l| l.strip_prefix("<<WIFI ").map(|s| s.trim().to_string()))
            {
                last = payload;
                if last.starts_with("connected:") || last.starts_with("failed") {
                    break;
                }
            }
        }
        Ok::<String, String>(last)
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

// Read the current Wi-Fi status (WIFI STATUS -> <<WIFI <payload>) and return
// the payload string, e.g. "connecting:home" / "connected:192.168.1.42".
#[tauri::command]
async fn usb_wifi_status(state: State<'_, Arc<AppState>>) -> Result<String, String> {
    let app = Arc::clone(state.inner());
    tauri::async_runtime::spawn_blocking(move || {
        let mut guard = app.serial.lock().map_err(|_| "serial lock poisoned")?;
        let port = guard.as_mut().ok_or("USB not connected")?;
        let lines = usb_command(port, "WIFI STATUS", &["<<WIFI"], Duration::from_secs(2))?;
        let payload = lines
            .iter()
            .rev()
            .find_map(|l| l.strip_prefix("<<WIFI ").map(|s| s.trim().to_string()))
            .unwrap_or_default();
        Ok::<String, String>(payload)
    })
    .await
    .map_err(|e| format!("join: {e}"))?
}

fn main() {
    tauri::Builder::default()
        .setup(|app| {
            app.manage(Arc::new(AppState::new()));
            Ok(())
        })
        .invoke_handler(tauri::generate_handler![
            get_workspace,
            set_workspace,
            list_agents,
            list_sessions,
            fleet_health,
            fleet_snapshot,
            ws_push,
            mqtt_connect,
            mqtt_publish,
            mqtt_disconnect,
            mqtt_status,
            usb_list_ports,
            usb_connect,
            usb_disconnect,
            usb_wifi_scan,
            usb_set_wifi,
            usb_wifi_status,
        ])
        .run(tauri::generate_context!())
        .expect("failed to start Tauri runtime");
}
