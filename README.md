<div align="center">

# 🪷 BWOC Monitor — `bwoc-penlee-sc01-plus`

**A physical fleet dashboard for a [BWOC framework](../bwoc-framwork) workspace.**
The Panlee SC01 Plus shows live fleet health, agent status, and session
counts on its LCD — a desk/wall display, themed with a lotus (ดอกบัว).

![MCU](https://img.shields.io/badge/MCU-ESP32--S3-black?logo=espressif)
![Build](https://img.shields.io/badge/build-PlatformIO-orange?logo=platformio)
![Display](https://img.shields.io/badge/graphics-LovyanGFX-blue)
![Host app](https://img.shields.io/badge/host--app-Tauri%202-24C8DB?logo=tauri)
![Transports](https://img.shields.io/badge/ingest-WS%20·%20USB%20·%20BLE%20·%20MQTT%20·%20HTTP-success)

</div>

---

## ✨ Features

- **Passive display, CLI is the source of truth** — the device runs no `bwoc`
  logic; a host composes a JSON snapshot and pushes it.
- **Five ingest transports**, one parser (`fleet_ingest()`): WebSocket, USB
  serial, BLE, MQTT (subscribe), and HTTP pull.
- **Standalone over the internet** — point the device at an MQTT broker or a
  snapshot URL and it fetches data itself, no host on the LAN.
- **USB-first arbitration** — a connected USB host wins; cloud transports yield.
- **Touch UI** — flip pages, a **Settings** screen with on-screen buttons, and
  a tap-to-switch data-source policy.
- **Flicker-free** — double-buffered through a PSRAM sprite; repaints only on
  change.

## 🧩 Hardware

| | |
|---|---|
| **Board** | Panlee SC01 Plus / WT32-SC01 Plus |
| **MCU** | ESP32-S3-WROOM-1 (native USB, 8 MB flash, PSRAM) |
| **Display** | 3.5″ 320×480 ST7796, 8-bit parallel |
| **Touch** | FT6336U capacitive (I²C) |

Pin map in [`include/pins.h`](./include/pins.h), board class in
[`include/lgfx_sc01_plus.hpp`](./include/lgfx_sc01_plus.hpp), datasheet
[`WT32-SC01_Plus_ESP32-S3_Datasheet.pdf`](./WT32-SC01_Plus_ESP32-S3_Datasheet.pdf).

## 🏗️ Architecture

```mermaid
flowchart LR
  CLI["bwoc CLI"] --> SRC

  subgraph SRC["host (source of truth)"]
    APP["Tauri host-app<br/>· tools/bwoc-push.py"]
  end

  APP -- "WebSocket :81" --> DEV
  APP -- "USB serial 115200" --> DEV
  APP -- "BLE (wifi-config)" --> DEV
  APP -- "publish (retained)" --> BRK[("MQTT broker")]
  BRK -- "subscribe" --> DEV
  URL[("HTTP snapshot URL")] -- "pull" --> DEV

  DEV["SC01 Plus<br/>fleet_ingest() → LCD"]
```

| Transport | Direction | Use | Driver |
|---|---|---|---|
| **WebSocket `:81`** | host → device | LAN push, one text frame | `ws_server.cpp` |
| **USB serial** | host → device | wired; data **and** config; no network | `usb.cpp` |
| **MQTT** | broker → device | retained snapshot + online/offline LWT | `cloud.cpp` |
| **HTTP pull** | device → URL | standalone polling, broker-less | `cloud.cpp` |
| **BLE** | host → device | Wi-Fi config only (no fleet data) | `ble.cpp` |

> [!NOTE]
> HTTP `:80` is **Wi-Fi provisioning only** (web UI + `/api/wifi/*` + `/api/info`);
> fleet data never ingests there. The firmware flags a snapshot **stale** (red
> banner) if no push arrives within `FLEET_STALE_MS` (default 15 s).

## 🖥️ Display

Header — lotus logo, `BWOC Monitor`, the fleet-health summary, a Wi-Fi glyph +
IP, a freshness dot, and the `SRC …` source pill. Below it a stat row
(agents / active / running / sessions / inbox) and the pages:

| Page | View |
|---|---|
| **0 · Overview** | fleet-health signals, each with an `ok`/`warn`/`info` dot |
| **1 · Agents** | per-agent rows: running dot, id, status pill, inbox |
| **2 · Settings** | Wi-Fi / SSID / IPs / Cloud / Source / Brightness + on-screen buttons (reachable even before the first snapshot) |
| **3 · Face** | screen-server mode — an animated robot face + streaming activity log (see below) |

**Touch** — tap the **body** to flip pages; on **Settings** the bottom-row
buttons act (`Bri −/+` backlight · `Scan` Wi-Fi · `Source` policy · `Mode`
STA→AP→BOTH). Tap the **header** to cycle the source policy.

## 🤖 Screen-server mode (robot face)

Turn the panel into a live **agent presence**: an animated robot face (eyes
blink/glance, mouth talks) over a scrolling **activity log**. The host streams
expression + text; receiving either snaps the panel into face mode.

```text
WHO  <agent-name>                                # nameplate at the top of the face
FACE <idle|think|talk|busy|coding|happy|error>   # set the expression
SAY  <text…>                                      # append an activity line (nudges "talk")
```

The `coding` expression focuses the eyes down with a `</>` glyph and a blinking
cursor. Over the **USB console** or a **WebSocket `:81`** text frame, e.g.:

```sh
python3 - <<'PY'
import glob, importlib.util
p = importlib.util.spec_from_file_location("push","tools/bwoc-push.py")
push = importlib.util.module_from_spec(p); p.loader.exec_module(push)
link = push.UsbLink(sorted(glob.glob("/dev/cu.usbmodem*"))[0])
link.command("FACE think"); link.command("SAY agent-erlang: scanning logs…")
PY
```

Tap the body to leave face mode (cycles back to the dashboard pages).

## ☁️ Standalone (no host on the LAN)

With internet, the device fetches data itself. Configure either cloud transport
over the USB console (persists to NVS):

```text
CLOUD MQTT <broker-host> <port> bwoc/fleet/snapshot   # subscribe a broker
CLOUD TLS 1                                            # TLS for the broker
CLOUD AUTH <user> <pass>                               # optional creds
CLOUD PULL https://host/fleet.json 15                  # or poll a URL every 15 s
CLOUD OFF                                              # back to push-only
CLOUD STATUS                                           # mode + connection state
```

MQTT needs a producer (the host-app publishing to the same broker/topic); PULL
needs a URL serving the snapshot JSON. Both require a working STA Wi-Fi link.

## 🔀 Source policy (USB-first)

When several transports are live, a **policy** decides who wins — shown as the
`SRC …` pill and **cycled by tapping the header**:

| Policy | Behaviour |
|---|---|
| **AUTO** *(default)* | cloud applies snapshots but **yields while USB is active** (host pushed over the cable within 8 s) — without dropping the MQTT connection |
| **USB** | cloud never applies; only USB / WS push feed the display |
| **CLOUD** | cloud always applies; USB priority ignored |

The choice persists in NVS.

## 🚀 Quick start

```sh
brew install platformio        # or: pipx install platformio

pio run                        # compile
pio run -t upload              # flash over USB-C (native USB, no IO0/RST dance)
pio device monitor             # serial @ 115200
```

### Provision Wi-Fi

First boot comes up in **Both** mode (STA + AP). Either:

- join the device AP `BWOC-XXXX` → open `http://192.168.4.1` → set Wi-Fi, or
- provision over the cable: `tools/bwoc-push.py --usb <port> --set-wifi 'SSID:PASS'`, or
- if creds are already in NVS, it auto-connects on boot.

The LCD header shows the STA IP once connected — point the pusher there.

## 📡 Push fleet data from a host

```sh
# over the LAN (WebSocket :81)
python3 tools/bwoc-push.py --device 192.168.1.42 --workspace ~/workspaces/bwoc --interval 5
#   one-shot: --once   ·   custom port: --device 192.168.1.42:81

# over USB (no network) — optionally provision Wi-Fi first
python3 tools/bwoc-push.py --usb /dev/cu.usbmodem101 --interval 5
python3 tools/bwoc-push.py --usb /dev/cu.usbmodem101 --set-wifi 'MySSID:secret' --once
```

> [!TIP]
> The pusher is **stdlib-only** — it carries a minimal RFC 6455 WebSocket client
> and a `termios` serial link, no `pip install`. It loops `bwoc list/sessions/fleet`
> and strips the Pali parenthetical from signal titles (the device font is ASCII).

## 🔌 Endpoints & payload

**Fleet data — WebSocket `:81`** (`ws_server.cpp`): connect, send one JSON
snapshot per push as a text frame; the device replies `{"ok":true}` (or
`{"error":"bad json"}`).

**Provisioning + status — HTTP `:80`** (`http_server.cpp`):

| Method | Path | Purpose |
|---|---|---|
| `GET` | `/` | config + live status web UI |
| `GET` | `/api/info` | wifi + latest snapshot + ws/ble status |
| `POST` | `/api/wifi/{connect,disconnect,forget,scan,mode}` | provisioning |
| `GET` | `/api/wifi/scan-result` | last AP scan (TSV) |

Canonical snapshot — shared by the firmware, `tools/bwoc-push.py`, and the
host-app:

```json
{
  "summary": "3 ok · 0 warn · 4 info",
  "counts":  { "agents": 9, "active": 9, "running": 0, "sessions": 6, "inbox": 361 },
  "signals": [{ "level": "ok", "title": "Regular meetings" }],
  "agents":  [{ "id": "agent-erlang", "status": "active", "running": false, "inbox": 361 }]
}
```

## 🗂️ Project layout

<details>
<summary>Firmware, tools, and host app</summary>

```text
platformio.ini              board, framework, lib_deps (LovyanGFX, ArduinoJson, NimBLE, WebSockets, PubSubClient)
include/
  pins.h                    SC01 Plus GPIO map (LCD / touch / I2S / SD)
  lgfx_sc01_plus.hpp        LovyanGFX board class (ST7796 + FT6336U + PWM BL)
  config.h                  non-secret defaults (rotation, brightness, stale/usb windows)
  fleet.h                   FleetData model + renderer + pages/settings API
  face.h                    robot-face screen-server mode (expr + text stream)
  display.h                 runtime brightness accessors (persisted)
  ws_server.h / usb.h       WebSocket + USB-console fleet-ingest APIs
  cloud.h                   MQTT subscribe + HTTP pull + source policy
  ble.h / wifi_provision.h  BLE wifi-config + NVS Wi-Fi provisioning
  http_server.h             HTTP provisioning surface
src/
  fleet.cpp                 JSON ingest + lotus + dashboard/settings renderer
  ws_server.cpp             WebSocket fleet-ingest server (:81)
  usb.cpp                   USB console — fleet ingest + wifi/cloud config
  cloud.cpp                 standalone ingest — MQTT + HTTP pull (NVS)
  face.cpp                  robot face renderer + activity-log ring buffer
  http_server.cpp           WebServer routes + web UI
  ble.cpp                   NimBLE Wi-Fi-config characteristics
  wifi_provision.cpp        Preferences + WiFi.begin() state machine
  main.cpp                  boot, render loop, touch (pages / settings / source)
tools/bwoc-push.py          host-side pusher — WebSocket + USB (stdlib only)
host-app/                   Tauri 2 macOS BWOC Monitor (dashboard + MQTT publisher)
WIRING.md                   pin reference + jumper notes
```

</details>

## 📝 Notes

> [!WARNING]
> Opening the USB serial port **resets the ESP32-S3** (USB-CDC auto-reset), so
> `--usb` opens once and streams — it never reopens per push.

> [!NOTE]
> **BLE is Wi-Fi config, not fleet data.** NimBLE exposes
> `scan/ssid/pass/apply/status` characteristics (service `6b1f5e00-…`) so the
> host-app can provision over Bluetooth with no shared LAN. Fleet snapshots flow
> over WebSocket / USB / MQTT (or chunked BLE from the host-app).

> [!TIP]
> The device font is ASCII (LovyanGFX `Font0`); the pusher strips non-ASCII so
> Pali signal names render cleanly. Swap in a Unicode font for the full
> `(abhiṇha-sannipāta)` terms on-device.
