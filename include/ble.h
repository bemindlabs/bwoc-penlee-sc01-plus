// BLE Wi-Fi provisioning surface for the BWOC Monitor.
//
// BLE is the *config* channel only — it carries no fleet data (that goes
// over the LAN WebSocket, port 81). A host connects, triggers a Wi-Fi
// scan, picks an SSID, and writes the credentials so the device joins the
// LAN. Custom service 6b1f5e00-…:
//
//   wifi-ssid   6b1f5e10-..  WRITE          SSID to join
//   wifi-pass   6b1f5e11-..  WRITE          password (write-only)
//   wifi-apply  6b1f5e12-..  WRITE  u8      1=save+connect 2=dc 3=forget 4=scan
//   wifi-status 6b1f5e13-..  READ/NOTIFY    "connecting:ssid" / "connected:ip" / …
//   wifi-scan   6b1f5e14-..  READ/NOTIFY    newline rows "<ssid>\t<rssi>"

#pragma once

void ble_init(const char* device_name);

// Push the latest Wi-Fi status / scan result to their characteristics and
// notify subscribers. Called from the main loop when wifi_provision
// reports a change.
void ble_publish_wifi_status(const char* status);
void ble_publish_wifi_scan(const char* result);

bool ble_is_connected();
