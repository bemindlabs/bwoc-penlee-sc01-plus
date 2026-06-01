// WiFi provisioning — see include/wifi_provision.h for the contract.

#include <Arduino.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <WiFi.h>

#include "wifi_provision.h"

namespace {

constexpr const char* NVS_NS  = "bwoc-mon";
constexpr const char* K_SSID  = "ssid";
constexpr const char* K_PASS  = "pass";
constexpr const char* K_MODE  = "mode";

constexpr uint32_t CONNECT_TIMEOUT_MS = 15000;

// Default AP password — 12 chars, valid for WPA2 (min 8). Customisable
// in a later revision via wifi-ap-pass characteristic; for now the
// password is fixed so the host-app always knows it.
constexpr const char* AP_DEFAULT_PASS = "robot12345678";

Preferences prefs;

char saved_ssid[33] = {0};
char saved_pass[65] = {0};
char ap_ssid[33]    = "RobotEye";       // overwritten by wifi_init()
uint8_t mode        = WIFI_M_STA;

WifiStatusKind kind        = WIFI_IDLE;
char           status_buf[80] = "idle";
bool           status_changed = false;
bool           connecting     = false;
uint32_t       connect_deadline = 0;

bool           scanning             = false;
char           scan_buf[480]        = {0};
bool           scan_result_changed  = false;

void set_status(WifiStatusKind k, const char* fmt, ...) {
  kind = k;
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(status_buf, sizeof(status_buf), fmt, ap);
  va_end(ap);
  status_changed = true;
  Serial.printf("[wifi] %s\n", status_buf);
}

void load_creds() {
  prefs.begin(NVS_NS, /*readonly=*/true);
  String s = prefs.getString(K_SSID, "");
  String p = prefs.getString(K_PASS, "");
  // Default to BOTH so a fresh device always brings up its AP (BWOC-XXXX)
  // for provisioning — STA-only would leave it undiscoverable until creds
  // are set. Matches the README ("first boot comes up in Both mode").
  mode     = (uint8_t)prefs.getUChar(K_MODE, WIFI_M_BOTH);
  prefs.end();
  strncpy(saved_ssid, s.c_str(), sizeof(saved_ssid) - 1);
  strncpy(saved_pass, p.c_str(), sizeof(saved_pass) - 1);
  saved_ssid[sizeof(saved_ssid) - 1] = 0;
  saved_pass[sizeof(saved_pass) - 1] = 0;
}

void save_creds() {
  prefs.begin(NVS_NS, /*readonly=*/false);
  prefs.putString(K_SSID, saved_ssid);
  prefs.putString(K_PASS, saved_pass);
  prefs.end();
}

void save_mode() {
  prefs.begin(NVS_NS, /*readonly=*/false);
  prefs.putUChar(K_MODE, mode);
  prefs.end();
}

const char* mode_name(uint8_t m) {
  switch (m) {
    case WIFI_M_OFF:  return "off";
    case WIFI_M_STA:  return "sta";
    case WIFI_M_AP:   return "ap";
    case WIFI_M_BOTH: return "both";
    default:          return "?";
  }
}

void apply_mode() {
  switch (mode) {
    case WIFI_M_OFF:
      WiFi.disconnect(true, false);
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_OFF);
      set_status(WIFI_IDLE, "mode:off");
      break;
    case WIFI_M_STA:
      WiFi.softAPdisconnect(true);
      WiFi.mode(WIFI_STA);
      set_status(WIFI_IDLE, "mode:sta");
      break;
    case WIFI_M_AP: {
      WiFi.disconnect(true, false);
      WiFi.mode(WIFI_AP);
      bool ok = WiFi.softAP(ap_ssid, AP_DEFAULT_PASS);
      Serial.printf("[wifi] softAP(%s, %s) -> %s, ip=%s\n",
                    ap_ssid, AP_DEFAULT_PASS, ok ? "ok" : "FAIL",
                    WiFi.softAPIP().toString().c_str());
      if (ok) {
        set_status(WIFI_CONNECTED, "ap:%s:%s",
                   ap_ssid, WiFi.softAPIP().toString().c_str());
      } else {
        set_status(WIFI_FAILED, "ap:failed");
      }
      break;
    }
    case WIFI_M_BOTH: {
      WiFi.mode(WIFI_AP_STA);
      bool ok = WiFi.softAP(ap_ssid, AP_DEFAULT_PASS);
      Serial.printf("[wifi] softAP(%s) -> %s, ip=%s\n",
                    ap_ssid, ok ? "ok" : "FAIL",
                    WiFi.softAPIP().toString().c_str());
      set_status(WIFI_IDLE, "mode:both ap:%s:%s",
                 ap_ssid, WiFi.softAPIP().toString().c_str());
      break;
    }
  }
}

void clear_creds() {
  prefs.begin(NVS_NS, /*readonly=*/false);
  prefs.remove(K_SSID);
  prefs.remove(K_PASS);
  prefs.end();
  saved_ssid[0] = 0;
  saved_pass[0] = 0;
}

void start_connect() {
  if (saved_ssid[0] == 0) {
    set_status(WIFI_FAILED, "failed:no-ssid");
    return;
  }
  // Keep the softAP alive when in BOTH mode — plain WIFI_STA would tear the
  // AP down and make the device undiscoverable mid-provisioning.
  WiFi.mode(mode == WIFI_M_BOTH ? WIFI_AP_STA : WIFI_STA);
  WiFi.begin(saved_ssid, saved_pass);
  connecting        = true;
  connect_deadline  = millis() + CONNECT_TIMEOUT_MS;
  set_status(WIFI_CONNECTING, "connecting:%s", saved_ssid);
}

}  // namespace

void wifi_init(const char* device_name) {
  load_creds();
  if (device_name && *device_name) {
    strncpy(ap_ssid, device_name, sizeof(ap_ssid) - 1);
    ap_ssid[sizeof(ap_ssid) - 1] = 0;
  }
  Serial.printf("[wifi] mode=%s ap-ssid=%s\n", mode_name(mode), ap_ssid);
  apply_mode();
  if ((mode == WIFI_M_STA || mode == WIFI_M_BOTH) && saved_ssid[0] != 0) {
    Serial.printf("[wifi] saved ssid=%s, auto-connecting\n", saved_ssid);
    start_connect();
  } else if (mode == WIFI_M_STA) {
    Serial.println("[wifi] no saved creds, idle");
  }
}

void poll_scan() {
  int n = WiFi.scanComplete();
  if (n == WIFI_SCAN_RUNNING) return;
  if (n == WIFI_SCAN_FAILED) {
    scanning = false;
    set_status(WIFI_IDLE, "scan:failed");
    return;
  }
  scan_buf[0] = 0;
  size_t written = 0;
  int    cap     = (n > 16) ? 16 : n;
  for (int i = 0; i < cap; ++i) {
    String  ssid = WiFi.SSID(i);
    int32_t rssi = WiFi.RSSI(i);
    if (ssid.length() == 0) continue;
    int avail = (int)sizeof(scan_buf) - (int)written - 1;
    if (avail < 32) break;
    int w = snprintf(scan_buf + written, avail, "%s\t%d\n",
                     ssid.c_str(), (int)rssi);
    if (w > 0 && w < avail) written += (size_t)w;
  }
  WiFi.scanDelete();
  scanning            = false;
  scan_result_changed = true;
  set_status(WIFI_IDLE, "scan:done:%d", (int)cap);
}

void wifi_tick() {
  if (scanning) {
    poll_scan();
    return;
  }
  if (!connecting) return;

  wl_status_t st = WiFi.status();
  if (st == WL_CONNECTED) {
    connecting = false;
    String ip = WiFi.localIP().toString();
    set_status(WIFI_CONNECTED, "connected:%s", ip.c_str());

    // Internet reachability probe — DNS resolve, then HTTP HEAD to
    // Google's generate_204 captive-portal endpoint (returns 204 with
    // no body). Brief blocking is acceptable here since this only runs
    // once per associate.
    IPAddress probe_ip;
    if (!WiFi.hostByName("clients3.google.com", probe_ip)) {
      set_status(WIFI_CONNECTED, "connected:%s:no-dns", ip.c_str());
      return;
    }
    HTTPClient http;
    http.setConnectTimeout(2000);
    http.setTimeout(2000);
    http.begin("http://clients3.google.com/generate_204");
    int code = http.GET();
    http.end();
    if (code == 204) {
      set_status(WIFI_CONNECTED, "connected:%s:inet", ip.c_str());
    } else {
      set_status(WIFI_CONNECTED, "connected:%s:no-inet:%d",
                 ip.c_str(), code);
    }
    return;
  }
  if (st == WL_CONNECT_FAILED || st == WL_NO_SSID_AVAIL) {
    connecting = false;
    set_status(WIFI_FAILED, "failed:%d", (int)st);
    return;
  }
  if ((int32_t)(millis() - connect_deadline) >= 0) {
    connecting = false;
    WiFi.disconnect(true, false);
    set_status(WIFI_FAILED, "failed:timeout");
  }
}

void wifi_set_ssid(const char* ssid) {
  if (!ssid) return;
  strncpy(saved_ssid, ssid, sizeof(saved_ssid) - 1);
  saved_ssid[sizeof(saved_ssid) - 1] = 0;
  Serial.printf("[wifi] ssid set: %s\n", saved_ssid);
}

void wifi_set_pass(const char* pass) {
  if (!pass) return;
  strncpy(saved_pass, pass, sizeof(saved_pass) - 1);
  saved_pass[sizeof(saved_pass) - 1] = 0;
  Serial.printf("[wifi] pass set (len=%u)\n", (unsigned)strlen(saved_pass));
}

void wifi_apply(uint8_t cmd) {
  switch (cmd) {
    case 1:
      save_creds();
      start_connect();
      break;
    case 2:
      WiFi.disconnect(true, false);
      connecting = false;
      set_status(WIFI_DISCONNECTED, "disconnected");
      break;
    case 3:
      WiFi.disconnect(true, true);
      connecting = false;
      clear_creds();
      set_status(WIFI_IDLE, "idle");
      break;
    case 4:
      // Scan without dropping the AP in BOTH mode (scan runs fine on the
      // STA interface of WIFI_AP_STA).
      WiFi.mode(mode == WIFI_M_BOTH ? WIFI_AP_STA : WIFI_STA);
      WiFi.scanNetworks(/*async=*/true);
      scanning   = true;
      connecting = false;
      set_status(WIFI_SCANNING, "scan:running");
      break;
    default:
      Serial.printf("[wifi] unknown apply cmd=%u\n", (unsigned)cmd);
      break;
  }
}

const char*    wifi_status_string()  { return status_buf; }
WifiStatusKind wifi_status_kind()    { return kind; }
const char*    wifi_current_ssid()   { return saved_ssid; }

void wifi_set_mode(uint8_t m) {
  if (m > WIFI_M_BOTH) return;
  if (m == mode) return;
  Serial.printf("[wifi] mode -> %s\n", mode_name(m));
  mode = m;
  save_mode();
  connecting = false;
  apply_mode();
}

uint8_t wifi_get_mode() { return mode; }

bool wifi_status_consume_change() {
  bool c = status_changed;
  status_changed = false;
  return c;
}

const char* wifi_scan_result() { return scan_buf; }

bool wifi_scan_result_consume_change() {
  bool c = scan_result_changed;
  scan_result_changed = false;
  return c;
}
