# BWOC Monitor — macOS app (Tauri 2)

A read-only desktop dashboard for a **BWOC framework** workspace. It
shells out to the `bwoc` CLI on a timer and renders three live panels:
**fleet health** (Aparihāniya-dhamma 7 signals), **agents** (registry +
status), and **sessions** (running daemons/tmux panes).

**Stack:** Rust + Tauri 2 + tokio + static HTML/JS. No npm, no Node,
no Vite.

## How it works

The CLI is the single source of truth — the app never reads workspace
files directly. The Rust side spawns `bwoc --workspace <path> …` as a
child process and exposes Tauri IPC commands the webview polls:

| command         | backs onto              | shape            |
| --------------- | ----------------------- | ---------------- |
| `list_agents`   | `bwoc list --json`      | `Agent[]`        |
| `list_sessions` | `bwoc sessions --json`  | `Session[]`      |
| `fleet_health`  | `bwoc fleet health`     | parsed signals   |
| `fleet_snapshot`| all three, composed     | `FleetSnapshot`  |
| `get_workspace` / `set_workspace` | in-memory state | `String` |

`fleet health` has no `--json` in v1, so the Rust side parses its block
structure (marker line + indented detail + summary) into
`{ level, title, detail }` signals.

The workspace defaults to `$BWOC_WORKSPACE`, falling back to
`$HOME/workspaces/bwoc`; change it from the header field at runtime.

## Shared fleet schema (with the device firmware)

`fleet_snapshot` emits the **canonical BWOC fleet payload** — the exact
JSON shape the [SC01 Plus device firmware](../) ingests over WebSocket
`:81` (or BLE) and exposes at `GET /api/info`. The desktop app, the
firmware (`include/fleet.h`), and [`tools/bwoc-push.py`](../tools/bwoc-push.py)
all agree on this shape, so any of them can produce or consume it:

```json
{
  "summary": "3 ok · 0 warn · 4 info",
  "counts":  {"agents":9,"active":9,"running":0,"sessions":7,"inbox":361},
  "signals": [{"level":"ok","title":"Regular meetings"}],
  "agents":  [{"id":"agent-erlang","status":"active","running":false,"inbox":361}]
}
```

Like the pusher, `fleet_snapshot` strips the Pali parenthetical from
signal titles (`Regular meetings (abhiṇha-sannipāta)` → `Regular
meetings`) so the device's ASCII font renders them cleanly. To drive a
physical device, point [`tools/bwoc-push.py`](../tools/bwoc-push.py) at
its IP — same data this app shows on screen.

## One-time setup

```sh
# Rust toolchain (if not already)
curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh

# Tauri CLI
cargo install tauri-cli --version "^2.0" --locked
```

`bwoc` must be on `PATH` (the app spawns it by name). Verify with
`which bwoc`.

## Run (dev)

```sh
cd /Users/lps/workspaces/bwoc/projects/bwoc-penlee-sc01-plus/host-app
cargo tauri dev
```

First build pulls Tauri + tokio and takes a few minutes. Subsequent
runs are incremental.

## Bundle (.app + .dmg)

Generate the icon set first (any 1024×1024 PNG works):

```sh
cargo tauri icon path/to/logo.png
cargo tauri build
```

Output lands in `src-tauri/target/release/bundle/`.

## Use

1. Confirm the **Workspace** field points at your BWOC workspace root
   (where `.bwoc/agents.toml` lives). Edit and press **Set** to repoint.
2. The dashboard refreshes automatically; toggle **auto** off or change
   the interval (2s–30s) in the header. **Refresh** forces a poll.
3. **Stat cards** summarize totals: agents, active, running, sessions,
   and aggregate inbox backlog.
4. **Fleet Health** lists each governance signal with an `ok`/`warn`/
   `info` badge; the summary line shows in the panel header.
5. **Agents** and **Sessions** tables show per-row status pills (active/
   stopped/retired, running/idle/stale). Errors from the CLI surface in
   the footer.

## Layout

```
host-app/
├── index.html, main.js, style.css   static frontend (no build step)
└── src-tauri/
    ├── Cargo.toml                   Rust deps (tokio, serde, tauri)
    ├── tauri.conf.json              window, bundle, identifier
    ├── build.rs                     tauri-build invocation
    ├── capabilities/default.json    IPC permissions
    ├── icons/                       (placeholder; see icons/README.md)
    └── src/main.rs                  bwoc CLI bridge + IPC commands
```
