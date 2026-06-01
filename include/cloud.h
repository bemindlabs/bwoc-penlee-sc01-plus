// Cloud transports — standalone fleet ingest over the network.
//
// Lets the device pull fleet data on its own (no desktop app on the LAN),
// over a LAN or internet link. Two modes, NVS-configured and persistent:
//
//   • MQTT  — subscribe a retained snapshot topic on a broker (LAN Mosquitto
//             or a TLS cloud broker). Publishes an online/offline LWT so the
//             broker reports the device's presence. Preferred: push, retained,
//             reconnect built-in.
//   • PULL  — periodic HTTP(S) GET of a snapshot URL. Broker-less standalone
//             over the internet; the device polls a cloud endpoint itself.
//
// Both feed the same fleet_ingest(). Requires a working STA Wi-Fi link; with
// no STA the module idles and the push transports (WS/USB/BLE) still work.
#pragma once

#include <cstdint>

void cloud_init(const char* client_id);
void cloud_tick();                 // call from loop()
bool cloud_take_fleet_dirty();     // true once after a snapshot lands
const char* cloud_status_string(); // short status for INFO / the header

// Config setters — persist to NVS and re-apply immediately. Selecting MQTT
// or PULL sets the active mode; cloud_disable() returns to push-only.
void cloud_set_mqtt(const char* host, uint16_t port, const char* topic);
void cloud_set_mqtt_auth(const char* user, const char* pass);
void cloud_set_tls(bool on);       // TLS for the MQTT broker
void cloud_set_pull(const char* url, uint16_t interval_s);
void cloud_disable();

uint8_t cloud_mode();              // 0=off 1=mqtt 2=pull

// Source policy — which transport wins, switchable from the touchscreen.
//   AUTO  : cloud applies snapshots, but yields while USB is active (USB-first)
//   USB   : cloud never applies — only USB / WS push feed the display
//   CLOUD : cloud always applies — ignore USB priority
enum SourcePref : uint8_t { SRC_AUTO = 0, SRC_USB = 1, SRC_CLOUD = 2 };
uint8_t     cloud_source_pref();
const char* cloud_source_pref_name();
void        cloud_cycle_source_pref();  // AUTO→USB→CLOUD→AUTO, persists
