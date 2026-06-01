// HTTP config/provisioning surface for the BWOC Monitor (port 80).
//
// Serves the Wi-Fi provisioning + status web UI and the supporting JSON
// endpoints. Fleet *data* arrives over the WebSocket server (port 81) or
// BLE — not here; this surface is for getting the device onto the LAN
// and showing where to point the host (ws://<ip>:81).
//
//   GET  /                 config + status web UI
//   GET  /api/info         JSON: wifi + fleet snapshot + ws/ble status
//   POST /api/wifi/*        connect / disconnect / forget / scan / mode
//   GET  /api/wifi/scan-result

#pragma once

void http_init();
void http_tick();
