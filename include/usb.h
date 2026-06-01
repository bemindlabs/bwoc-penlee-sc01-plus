// USB serial console — a wired transport for config + fleet data.
//
// Runs over the native USB-CDC Serial (115200). With a cable the host can
// push fleet snapshots AND drive Wi-Fi provisioning, so the device is fully
// usable with no wireless link (handy when the AP/STA path is unavailable).
//
// Newline-delimited line protocol. Host → device commands (first token is
// case-insensitive):
//   PING                      -> "<<PONG"
//   INFO                      -> "<<INFO {json}"   wifi + fleet snapshot
//   FLEET {json}              -> ingest a snapshot ("<<OK fleet" / "<<ERR …")
//   WIFI SSID <ssid>          -> stage SSID
//   WIFI PASS <pass>          -> stage password
//   WIFI APPLY <n>            -> 1=save+connect 2=disconnect 3=forget 4=scan
//   WIFI MODE <n>             -> 0=off 1=sta 2=ap 3=both
//   WIFI STATUS               -> "<<WIFI <status>"
//   WIFI SCAN                 -> trigger scan ("<<OK scan")
//   WIFI SCANRESULT           -> "<<SCAN / <<NET ssid\trssi / <<END"
//
// Device replies are prefixed "<<" and async events "!!", so the host can
// filter them from the plain "[tag]" human-readable debug logs on the same
// stream. Mirrors the WebSocket/BLE transports — same fleet_ingest().
#pragma once

void usb_init();
void usb_tick();               // call from loop()

// True once after a snapshot is received + parsed, so the loop repaints.
bool usb_take_fleet_dirty();

// True while a host has sent a USB command within USB_ACTIVE_MS — used by
// the AUTO source policy to make USB authoritative over the cloud transports.
bool usb_is_active();

// Push Wi-Fi state changes to the host as "!!" events / "<<" lines. Called
// from the main loop alongside the BLE publishers.
void usb_emit_wifi_status(const char* status);
void usb_emit_wifi_scan(const char* tsv);
