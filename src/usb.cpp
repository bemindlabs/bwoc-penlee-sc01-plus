// USB serial console — see include/usb.h.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <cstdarg>
#include <cstdlib>
#include <cstring>
#include <strings.h>  // strcasecmp

#include "cloud.h"
#include "config.h"
#include "face.h"
#include "fleet.h"
#include "usb.h"
#include "wifi_provision.h"

namespace {

constexpr size_t LINE_CAP = 2048;  // fits a full fleet snapshot on one line

char     line[LINE_CAP];
size_t   line_len   = 0;
bool     g_dirty    = false;
uint32_t g_last_rx  = 0;      // millis() of the last received line
bool     g_seen_rx  = false;  // any line received since boot

bool tok_eq(const char* a, const char* b) { return strcasecmp(a, b) == 0; }

// A protocol reply line, prefixed "<<" so the host can tell it apart from
// the plain "[tag]" debug logs sharing this stream.
void reply(const char* fmt, ...) {
  char buf[160];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof(buf), fmt, ap);
  va_end(ap);
  Serial.print("<<");
  Serial.println(buf);
}

void emit_info() {
  const FleetData& d = fleet_data();
  JsonDocument doc;
  JsonObject w = doc["wifi"].to<JsonObject>();
  w["mode"]   = wifi_get_mode();
  w["status"] = wifi_status_string();
  w["ssid"]   = wifi_current_ssid();
  w["sta_ip"] = WiFi.localIP().toString();
  w["ap_ip"]  = WiFi.softAPIP().toString();
  doc["fleet_valid"] = d.valid;
  doc["summary"]     = d.summary;
  doc["stale"]       = d.valid && (millis() - d.updated_ms) > FLEET_STALE_MS;
  JsonObject c = doc["cloud"].to<JsonObject>();
  c["mode"]   = cloud_mode();  // 0=off 1=mqtt 2=pull
  c["status"] = cloud_status_string();
  c["src"]    = cloud_source_pref_name();  // AUTO|USB|CLOUD
  c["usb_active"] = usb_is_active();
  String out;
  serializeJson(doc, out);
  Serial.print("<<INFO ");
  Serial.println(out);
}

void handle_wifi(char* args) {
  char* sub = strtok(args, " ");
  if (!sub) { reply("ERR wifi:nosub"); return; }
  char* rest = strtok(nullptr, "");  // remainder of the line, may be null

  if (tok_eq(sub, "ssid")) {
    wifi_set_ssid(rest ? rest : "");
    reply("OK ssid");
  } else if (tok_eq(sub, "pass")) {
    wifi_set_pass(rest ? rest : "");
    reply("OK pass");
  } else if (tok_eq(sub, "apply")) {
    uint8_t n = rest ? (uint8_t)atoi(rest) : 1;
    wifi_apply(n);
    reply("OK apply %u", n);
  } else if (tok_eq(sub, "mode")) {
    uint8_t n = rest ? (uint8_t)atoi(rest) : WIFI_M_BOTH;
    wifi_set_mode(n);
    reply("OK mode %u", n);
  } else if (tok_eq(sub, "status")) {
    reply("WIFI %s", wifi_status_string());
  } else if (tok_eq(sub, "scan")) {
    wifi_apply(4);
    reply("OK scan");
  } else if (tok_eq(sub, "scanresult")) {
    usb_emit_wifi_scan(wifi_scan_result());
  } else {
    reply("ERR wifi:unknown");
  }
}

void handle_cloud(char* args) {
  char* sub = strtok(args, " ");
  if (!sub) { reply("ERR cloud:nosub"); return; }

  if (strcasecmp(sub, "mqtt") == 0) {
    // CLOUD MQTT <host> <port> <topic>
    char* host  = strtok(nullptr, " ");
    char* port  = strtok(nullptr, " ");
    char* topic = strtok(nullptr, "");  // rest of line (topics have no spaces)
    if (!host || !port || !topic) { reply("ERR cloud:mqtt usage:host port topic"); return; }
    cloud_set_mqtt(host, (uint16_t)atoi(port), topic);
    reply("OK cloud mqtt %s:%s", host, port);
  } else if (strcasecmp(sub, "auth") == 0) {
    // CLOUD AUTH <user> <pass>
    char* user = strtok(nullptr, " ");
    char* pass = strtok(nullptr, "");
    cloud_set_mqtt_auth(user ? user : "", pass ? pass : "");
    reply("OK cloud auth");
  } else if (strcasecmp(sub, "tls") == 0) {
    char* on = strtok(nullptr, " ");
    cloud_set_tls(on && atoi(on) != 0);
    reply("OK cloud tls %d", on ? atoi(on) : 0);
  } else if (strcasecmp(sub, "pull") == 0) {
    // CLOUD PULL <url> <interval_s>
    char* url  = strtok(nullptr, " ");
    char* secs = strtok(nullptr, " ");
    if (!url) { reply("ERR cloud:pull usage:url interval"); return; }
    cloud_set_pull(url, secs ? (uint16_t)atoi(secs) : 10);
    reply("OK cloud pull %s", url);
  } else if (strcasecmp(sub, "off") == 0) {
    cloud_disable();
    reply("OK cloud off");
  } else if (strcasecmp(sub, "status") == 0) {
    reply("CLOUD %u %s", cloud_mode(), cloud_status_string());
  } else {
    reply("ERR cloud:unknown");
  }
}

void process_line() {
  char* p = line;
  while (*p == ' ' || *p == '\t') ++p;
  if (*p == 0) return;  // blank line

  char* cmd  = p;
  char* sp   = strchr(p, ' ');
  char* args = nullptr;
  if (sp) {
    *sp  = 0;
    args = sp + 1;
  }

  if (tok_eq(cmd, "ping")) {
    reply("PONG");
  } else if (tok_eq(cmd, "info")) {
    emit_info();
  } else if (tok_eq(cmd, "fleet")) {
    if (!args || !*args) {
      reply("ERR fleet:empty");
    } else if (fleet_ingest(args, millis())) {
      g_dirty = true;
      reply("OK fleet");
    } else {
      reply("ERR fleet:badjson");
    }
  } else if (tok_eq(cmd, "wifi")) {
    handle_wifi(args ? args : (char*)"");
  } else if (tok_eq(cmd, "cloud")) {
    handle_cloud(args ? args : (char*)"");
  } else if (tok_eq(cmd, "face")) {
    if (args && face_set_expr(args)) reply("OK face %s", args);
    else reply("ERR face:expr idle|think|talk|busy|happy|error");
  } else if (tok_eq(cmd, "say")) {
    face_say(args ? args : "");
    reply("OK say -> %s", face_expr_name());  // echo the auto-detected mood
  } else if (tok_eq(cmd, "who")) {
    face_set_agent(args ? args : "");
    reply("OK who");
  } else {
    reply("ERR unknown:%s", cmd);
  }
}

}  // namespace

void usb_init() {
  // Serial is begun in setup(); announce the console so a host knows the
  // device has (re)booted and is ready for commands.
  Serial.println("<<READY bwoc-usb v1");
}

void usb_tick() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;  // tolerate CRLF
    if (c == '\n') {
      line[line_len] = 0;
      g_last_rx = millis();   // mark USB active (a host is talking to us)
      g_seen_rx = true;
      process_line();
      line_len = 0;
    } else if (line_len < LINE_CAP - 1) {
      line[line_len++] = c;
    } else {
      line_len = 0;  // overrun — drop the line rather than corrupt it
      reply("ERR overflow");
    }
  }
}

bool usb_take_fleet_dirty() {
  if (!g_dirty) return false;
  g_dirty = false;
  return true;
}

bool usb_is_active() {
  return g_seen_rx && (millis() - g_last_rx) < USB_ACTIVE_MS;
}

void usb_emit_wifi_status(const char* status) {
  Serial.print("!!WIFI ");
  Serial.println(status ? status : "");
}

void usb_emit_wifi_scan(const char* tsv) {
  // tsv: newline-delimited "ssid\trssi" rows — re-emit as discrete lines so
  // the host parses one network per line.
  Serial.println("<<SCAN");
  const char* start = tsv;
  while (start && *start) {
    const char* nl  = strchr(start, '\n');
    size_t      len = nl ? (size_t)(nl - start) : strlen(start);
    if (len > 0) {
      Serial.print("<<NET ");
      Serial.write(reinterpret_cast<const uint8_t*>(start), len);
      Serial.println();
    }
    if (!nl) break;
    start = nl + 1;
  }
  Serial.println("<<END");
}
