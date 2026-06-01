// WiFi provisioning over BLE.
//
// Stores SSID + password in NVS via the Arduino Preferences library,
// drives connection attempts, and surfaces a single text status string
// the BLE layer can read or notify.

#pragma once

#include <cstdint>

enum WifiStatusKind : uint8_t {
  WIFI_IDLE = 0,
  WIFI_CONNECTING,
  WIFI_CONNECTED,
  WIFI_FAILED,
  WIFI_DISCONNECTED,
  WIFI_SCANNING,
};

// Operational modes — match the host-app mode dropdown.
enum WifiMode : uint8_t {
  WIFI_M_OFF  = 0,    // radio off
  WIFI_M_STA  = 1,    // station — join an existing AP (default)
  WIFI_M_AP   = 2,    // hotspot — broadcast our own AP
  WIFI_M_BOTH = 3,    // station + AP simultaneously
};

// device_name is used as the AP SSID when WIFI_M_AP / WIFI_M_BOTH are
// active.
void wifi_init(const char* device_name);
void wifi_tick();      // call from loop() — runs the small state machine

void wifi_set_ssid(const char* ssid);
void wifi_set_pass(const char* pass);

void     wifi_set_mode(uint8_t mode);
uint8_t  wifi_get_mode();

// apply: 1=save creds + (re)connect, 2=disconnect, 3=forget creds, 4=scan.
void wifi_apply(uint8_t cmd);

// Latest scan result: newline-delimited rows, each row "<ssid>\t<rssi>".
// Empty until the first scan completes.
const char* wifi_scan_result();
bool        wifi_scan_result_consume_change();

// Snapshot of the current status as a short ASCII string. Examples:
//   "idle"
//   "connecting:home-wifi"
//   "connected:192.168.1.42"
//   "failed:WL_NO_SSID_AVAIL"
const char* wifi_status_string();
WifiStatusKind wifi_status_kind();

// Returns true once if the status changed since the last call. Used by
// the BLE layer to know when to send a notify.
bool wifi_status_consume_change();

const char* wifi_current_ssid();   // saved SSID (may be empty)
