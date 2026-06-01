// LAN WebSocket fleet-ingest server for the BWOC Monitor.
//
// Listens on ws://<device-ip>:WS_PORT. A host (the Tauri BWOC Monitor)
// connects and sends one fleet-snapshot JSON per push as a text frame —
// no chunking (unlike BLE), reliable on the LAN. The payload is the same
// schema the device parses over BLE (fleet_ingest()).

#pragma once

void ws_init();
void ws_tick();   // call from loop()

// True once after a snapshot is received + parsed, so the loop repaints.
bool ws_take_fleet_dirty();

int ws_client_count();
