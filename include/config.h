// Compile-time defaults for the BWOC Monitor firmware.
// Runtime-configurable values (Wi-Fi) live in NVS via wifi_provision;
// this header is only for non-secret build-time tunables.

#pragma once

// Display.
#define LCD_ROTATION       1     // 0..3 — 1 = landscape, USB on the right
#define LCD_BRIGHTNESS    220    // 0..255 — default; runtime value persists in NVS
#define BRIGHTNESS_MIN     20    // floor so the Settings page can't black out the panel

// Mark the snapshot stale when no BLE push arrives within this window.
// The host should push faster than this. The dashboard repaints only on
// change (new payload, page flip, stale transition) — never on a timer —
// so the panel does not flicker.
#define FLEET_STALE_MS    15000

// Touch debounce for page flips (ms).
#define TOUCH_DEBOUNCE_MS  150

// Header height (px) — taps above this switch the data source; taps below
// flip the dashboard page.
#define HEADER_H            40

// USB-first window: while a host has sent a USB command within this long,
// the device treats USB as active. In the AUTO source policy the autonomous
// cloud transports (MQTT/HTTP-pull) yield while USB is active — they keep
// their connection but stop applying snapshots, so they cannot overwrite the
// USB-pushed data.
#define USB_ACTIVE_MS     8000

// LAN WebSocket server port — the host pushes fleet snapshots here as a
// single text frame. HTTP config/provisioning UI stays on port 80.
#define WS_PORT  81
