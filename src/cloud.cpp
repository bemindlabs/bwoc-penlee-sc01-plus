// Cloud transports — see include/cloud.h.

#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <PubSubClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <cstdarg>
#include <cstring>
#include <strings.h>  // strncasecmp

#include "cloud.h"
#include "config.h"
#include "face.h"
#include "fleet.h"
#include "usb.h"

namespace {

constexpr const char* NVS = "bwoc-cloud";

enum { MODE_OFF = 0, MODE_MQTT = 1, MODE_PULL = 2 };

// Persisted config.
char     g_host[64]     = "";
uint16_t g_port         = 1883;
char     g_topic[96]    = "";
char     g_face_topic[112] = "";  // sibling chat/face topic, derived on connect
char     g_user[48]     = "";
char     g_pass[64]     = "";
bool     g_tls          = false;
char     g_pull_url[192] = "";
uint16_t g_pull_secs    = 10;
uint8_t  g_mode         = MODE_OFF;
uint8_t  g_pref         = SRC_AUTO;  // source policy (touchscreen-switchable)

char     g_client_id[24] = "bwoc";
char     g_status[96]    = "cloud:off";

// Runtime.
WiFiClient       net_plain;
WiFiClientSecure net_tls;
PubSubClient     mqtt;
uint32_t         next_attempt = 0;
uint32_t         next_pull    = 0;
bool             g_dirty      = false;

void set_status(const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(g_status, sizeof(g_status), fmt, ap);
  va_end(ap);
}

void copy_str(char* dst, size_t cap, const String& src) {
  strncpy(dst, src.c_str(), cap - 1);
  dst[cap - 1] = 0;
}

void load() {
  Preferences p;
  p.begin(NVS, /*readonly=*/true);
  copy_str(g_host, sizeof(g_host), p.getString("host", ""));
  g_port = (uint16_t)p.getUShort("port", 1883);
  copy_str(g_topic, sizeof(g_topic), p.getString("topic", ""));
  copy_str(g_user, sizeof(g_user), p.getString("user", ""));
  copy_str(g_pass, sizeof(g_pass), p.getString("pass", ""));
  g_tls = p.getBool("tls", false);
  copy_str(g_pull_url, sizeof(g_pull_url), p.getString("pull", ""));
  g_pull_secs = (uint16_t)p.getUShort("pullsec", 10);
  g_mode = (uint8_t)p.getUChar("mode", MODE_OFF);
  g_pref = (uint8_t)p.getUChar("pref", SRC_AUTO);
  p.end();
}

// Whether the cloud transports may apply an incoming snapshot right now,
// per the source policy. AUTO yields to an active USB host (USB-first).
bool apply_allowed() {
  switch (g_pref) {
    case SRC_USB:   return false;
    case SRC_CLOUD: return true;
    default:        return !usb_is_active();
  }
}

void save() {
  Preferences p;
  p.begin(NVS, /*readonly=*/false);
  p.putString("host", g_host);
  p.putUShort("port", g_port);
  p.putString("topic", g_topic);
  p.putString("user", g_user);
  p.putString("pass", g_pass);
  p.putBool("tls", g_tls);
  p.putString("pull", g_pull_url);
  p.putUShort("pullsec", g_pull_secs);
  p.putUChar("mode", g_mode);
  p.putUChar("pref", g_pref);
  p.end();
}

// Re-apply after a config change: drop any live MQTT link and force an
// immediate (re)connect / pull on the next tick.
void reapply() {
  if (mqtt.connected()) mqtt.disconnect();
  next_attempt = 0;
  next_pull    = 0;
  if (g_mode == MODE_OFF) set_status("cloud:off");
  else set_status(g_mode == MODE_MQTT ? "mqtt:configured" : "pull:configured");
}

// --- MQTT ------------------------------------------------------------------

// Route a chat/face control line to the face module (interrupts the display).
void route_face(const char* msg) {
  if (!strncasecmp(msg, "FACE ", 5))      face_set_expr(msg + 5);
  else if (!strncasecmp(msg, "SAY ", 4))  face_say(msg + 4);
  else if (!strncasecmp(msg, "WHO ", 4))  face_set_agent(msg + 4);
  else                                    face_say(msg);  // bare text = a chat line
}

void on_message(char* topic, byte* payload, unsigned int len) {
  static char buf[2049];  // matches setBufferSize below
  unsigned int n = len < sizeof(buf) - 1 ? len : sizeof(buf) - 1;
  memcpy(buf, payload, n);
  buf[n] = 0;

  // Chat/face topic → drive the robot face (always applies; it's an explicit
  // interrupt, not fleet data, so the USB-first policy doesn't gate it).
  if (g_face_topic[0] && strcmp(topic, g_face_topic) == 0) {
    route_face(buf);
    set_status("mqtt:face");
    return;
  }

  // Snapshot topic → fleet data; yields to USB per the source policy.
  if (!apply_allowed()) {
    set_status("mqtt:held(%s)", cloud_source_pref_name());
    return;
  }
  if (fleet_ingest(buf, millis())) {
    g_dirty = true;
    set_status("mqtt:rx %uB", n);
  } else {
    set_status("mqtt:badjson");
  }
}

bool mqtt_connect() {
  mqtt.setClient(g_tls ? (Client&)net_tls : (Client&)net_plain);
  if (g_tls) net_tls.setInsecure();  // v1: skip cert pinning (TODO: setCACert)
  mqtt.setServer(g_host, g_port);
  mqtt.setBufferSize(2048);          // fleet snapshots are ~1–2 KB
  mqtt.setCallback(on_message);

  // Derive the chat/face sibling topic: "…/snapshot" → "…/face", else append.
  {
    size_t tl = strlen(g_topic);
    const char* suf = "/snapshot";
    size_t sl = strlen(suf);
    if (tl > sl && strcmp(g_topic + tl - sl, suf) == 0)
      snprintf(g_face_topic, sizeof(g_face_topic), "%.*s/face", (int)(tl - sl), g_topic);
    else
      snprintf(g_face_topic, sizeof(g_face_topic), "%s/face", g_topic);
  }

  char will[128];
  snprintf(will, sizeof(will), "%s/lwt", g_topic);
  bool ok = mqtt.connect(g_client_id,
                         g_user[0] ? g_user : nullptr,
                         g_pass[0] ? g_pass : nullptr,
                         will, 0, /*retain=*/true, "offline");
  if (ok) {
    mqtt.publish(will, "online", /*retain=*/true);
    mqtt.subscribe(g_topic);        // fleet snapshots
    mqtt.subscribe(g_face_topic);   // chat/face control lines
    set_status("mqtt:connected %s", g_host);
    Serial.printf("[cloud] mqtt connected %s:%u snap=%s face=%s\n",
                  g_host, g_port, g_topic, g_face_topic);
  } else {
    set_status("mqtt:retry rc=%d", mqtt.state());
    Serial.printf("[cloud] mqtt connect failed rc=%d\n", mqtt.state());
  }
  return ok;
}

// --- HTTP pull -------------------------------------------------------------

void do_pull() {
  if (!apply_allowed()) {  // skip the network round-trip entirely
    set_status("pull:held(%s)", cloud_source_pref_name());
    return;
  }
  HTTPClient http;
  bool https = strncmp(g_pull_url, "https://", 8) == 0;
  bool begun;
  if (https) {
    net_tls.setInsecure();
    begun = http.begin(net_tls, g_pull_url);
  } else {
    begun = http.begin(g_pull_url);
  }
  if (!begun) { set_status("pull:begin-fail"); return; }
  http.setConnectTimeout(4000);
  http.setTimeout(4000);
  int code = http.GET();
  if (code == 200) {
    String body = http.getString();
    if (fleet_ingest(body.c_str(), millis())) {
      g_dirty = true;
      set_status("pull:200 %dB", body.length());
    } else {
      set_status("pull:badjson");
    }
  } else {
    set_status("pull:http %d", code);
  }
  http.end();
}

}  // namespace

void cloud_init(const char* client_id) {
  if (client_id && *client_id) {
    strncpy(g_client_id, client_id, sizeof(g_client_id) - 1);
    g_client_id[sizeof(g_client_id) - 1] = 0;
  }
  load();
  if (g_mode == MODE_OFF) set_status("cloud:off");
  else set_status(g_mode == MODE_MQTT ? "mqtt:configured" : "pull:configured");
  Serial.printf("[cloud] mode=%u host=%s topic=%s pull=%s\n",
                g_mode, g_host, g_topic, g_pull_url);
}

void cloud_tick() {
  if (g_mode == MODE_OFF) return;
  if (WiFi.status() != WL_CONNECTED) {
    set_status("cloud:no-wifi");
    return;
  }
  uint32_t now = millis();
  if (g_mode == MODE_MQTT) {
    if (!mqtt.connected()) {
      if ((int32_t)(now - next_attempt) >= 0) {
        next_attempt = now + 5000;  // throttle reconnects
        mqtt_connect();
      }
    } else {
      mqtt.loop();
    }
  } else if (g_mode == MODE_PULL) {
    if ((int32_t)(now - next_pull) >= 0) {
      next_pull = now + (uint32_t)g_pull_secs * 1000;
      do_pull();
    }
  }
}

bool cloud_take_fleet_dirty() {
  if (!g_dirty) return false;
  g_dirty = false;
  return true;
}

const char* cloud_status_string() { return g_status; }
uint8_t     cloud_mode() { return g_mode; }

void cloud_set_mqtt(const char* host, uint16_t port, const char* topic) {
  strncpy(g_host, host ? host : "", sizeof(g_host) - 1);
  g_host[sizeof(g_host) - 1] = 0;
  g_port = port ? port : 1883;
  strncpy(g_topic, topic ? topic : "", sizeof(g_topic) - 1);
  g_topic[sizeof(g_topic) - 1] = 0;
  g_mode = MODE_MQTT;
  save();
  reapply();
}

void cloud_set_mqtt_auth(const char* user, const char* pass) {
  strncpy(g_user, user ? user : "", sizeof(g_user) - 1);
  g_user[sizeof(g_user) - 1] = 0;
  strncpy(g_pass, pass ? pass : "", sizeof(g_pass) - 1);
  g_pass[sizeof(g_pass) - 1] = 0;
  save();
  reapply();
}

void cloud_set_tls(bool on) {
  g_tls = on;
  save();
  reapply();
}

void cloud_set_pull(const char* url, uint16_t interval_s) {
  strncpy(g_pull_url, url ? url : "", sizeof(g_pull_url) - 1);
  g_pull_url[sizeof(g_pull_url) - 1] = 0;
  g_pull_secs = interval_s ? interval_s : 10;
  g_mode = MODE_PULL;
  save();
  reapply();
}

void cloud_disable() {
  g_mode = MODE_OFF;
  save();
  reapply();
}

uint8_t cloud_source_pref() { return g_pref; }

const char* cloud_source_pref_name() {
  switch (g_pref) {
    case SRC_USB:   return "USB";
    case SRC_CLOUD: return "CLOUD";
    default:        return "AUTO";
  }
}

void cloud_cycle_source_pref() {
  g_pref = (g_pref + 1) % 3;  // AUTO → USB → CLOUD → AUTO
  save();
  Serial.printf("[cloud] source pref -> %s\n", cloud_source_pref_name());
}
