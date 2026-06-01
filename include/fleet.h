// BWOC fleet dashboard — data model + LCD renderer.
//
// The device is a passive display: a host-side pusher runs the `bwoc`
// CLI and sends a composed JSON snapshot over WebSocket :81 (or BLE).
// fleet_ingest() parses it into the FleetData below; the main loop
// renders it. No bwoc logic lives on the device — the CLI stays the
// single source of truth.

#pragma once

#include <cstdint>
#include "lgfx_sc01_plus.hpp"

constexpr int FLEET_MAX_AGENTS  = 16;
constexpr int FLEET_MAX_SIGNALS = 8;

// Health level for a fleet signal — drives the dot colour.
enum FleetLevel : uint8_t {
  LVL_OK   = 0,
  LVL_WARN = 1,
  LVL_INFO = 2,
};

struct FleetAgent {
  char    id[28];
  char    status[12];   // active / stopped / retired / ...
  bool    running;
  uint32_t inbox;
};

struct FleetSignal {
  char       title[44];
  FleetLevel level;
};

struct FleetData {
  // Aggregate counts shown in the stat row.
  int      total;
  int      active;
  int      running;
  int      sessions;
  uint32_t inbox;

  char summary[64];     // e.g. "3 ok · 0 warn · 4 info"

  FleetSignal signals[FLEET_MAX_SIGNALS];
  int         signal_count;

  FleetAgent agents[FLEET_MAX_AGENTS];
  int        agent_count;

  uint32_t updated_ms;  // millis() at last successful ingest
  bool     valid;       // false until the first payload lands
};

// Parse a JSON payload (a WebSocket text frame, or a reassembled BLE
// push) into the shared FleetData. Returns true on success. Thread-note:
// called from the WS/BLE callbacks (same core as the render loop on this
// single-task sketch), so no locking is needed.
bool fleet_ingest(const char* json, uint32_t now_ms);

// Read-only access to the latest snapshot for renderer + web UI.
const FleetData& fleet_data();

// Render the dashboard into an off-screen sprite (flicker-free — the
// caller pushSprite()s it). `page` selects which view (0 = overview with
// stats + health signals, 1 = agent list, 2 = settings). `now_ms` drives
// the stale banner once data ages past the timeout.
void fleet_render(lgfx::LGFX_Sprite& g, int page, uint32_t now_ms);

// Splash shown before the first payload arrives (lotus + waiting hint).
void fleet_render_splash(lgfx::LGFX_Sprite& g, const char* line1,
                         const char* line2);

// Pages, cycled by tapping the dashboard body.
enum FleetPage : int {
  FLEET_PAGE_OVERVIEW = 0,
  FLEET_PAGE_AGENTS   = 1,
  FLEET_PAGE_SETTINGS = 2,
  FLEET_PAGE_FACE     = 3,  // robot-face screen-server mode (rendered by face.cpp)
};
constexpr int FLEET_PAGE_COUNT = 4;

// Touch targets on the Settings page (page 2). main.cpp hit-tests a body
// tap against these and dispatches the action; SA_NONE means "empty area".
enum SettingsAction : uint8_t {
  SA_NONE = 0,
  SA_BRIGHT_DOWN,
  SA_BRIGHT_UP,
  SA_WIFI_SCAN,
  SA_SOURCE,
  SA_WIFI_MODE,
};
SettingsAction fleet_settings_hit(int x, int y);

// True when a tap hits the "CHAT >" button (bottom-right of the dashboard
// pages) — the loop then jumps to the face/chat-stream page.
bool fleet_chat_hit(int x, int y);

// Agents-page scrolling. The list pages through all agents; tapping the
// bottom-left footer advances one page (wraps to the top at the end).
bool fleet_agents_can_scroll();          // list overflows the screen
bool fleet_listmore_hit(int x, int y);   // tap landed on the scroll footer
void fleet_agents_scroll();              // advance one page (wrap)
