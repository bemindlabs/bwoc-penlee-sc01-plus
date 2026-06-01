// BWOC Monitor — Panlee/WT32-SC01 Plus fleet dashboard.
//
// A passive display for a BWOC framework workspace. A host (the Tauri
// BWOC Monitor) pushes a fleet-snapshot JSON over either:
//   • a LAN WebSocket (ws://<device-ip>:WS_PORT) — reliable, no chunking
//   • BLE (chunked) — when there is no shared LAN
// Both feed the same fleet_ingest(); the device renders fleet health,
// agent status, and session counts.
//
// Wi-Fi is provisioned via the on-device AP web config (port 80). The
// dashboard is double-buffered through a PSRAM sprite and repaints only
// on change, so the panel never flickers. Touch flips pages.

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>

#include "ble.h"
#include "cloud.h"
#include "config.h"
#include "display.h"
#include "face.h"
#include "fleet.h"
#include "http_server.h"
#include "lgfx_sc01_plus.hpp"
#include "usb.h"
#include "wifi_provision.h"
#include "ws_server.h"

namespace {

LGFX_SC01Plus     lcd;
lgfx::LGFX_Sprite canvas(&lcd);
bool              have_canvas = false;

char     ap_name[24];
int      page       = 0;
bool     dirty      = true;
bool     last_stale = false;
bool     last_link  = false;   // ws-client-or-ble-connected, for splash repaint
uint8_t  g_brightness = LCD_BRIGHTNESS;

bool     touch_held    = false;
uint32_t touch_release = 0;

bool any_link() { return ble_is_connected() || ws_client_count() > 0; }

void paint(uint32_t now) {
  // Robot-face screen-server mode renders full-screen on its own.
  if (page == FLEET_PAGE_FACE) {
    face_render(canvas, now);
    canvas.pushSprite(0, 0);
    return;
  }
  // Settings renders on its own (works before any snapshot arrives).
  if (page == FLEET_PAGE_SETTINGS) {
    fleet_render(canvas, page, now);
    canvas.pushSprite(0, 0);
    return;
  }
  if (!fleet_data().valid) {
    char line2[64];
    if (any_link()) {
      snprintf(line2, sizeof(line2), "linked — push a snapshot");
    } else {
      String ip = (WiFi.localIP() != IPAddress(0, 0, 0, 0))
                      ? WiFi.localIP().toString()
                      : WiFi.softAPIP().toString();
      snprintf(line2, sizeof(line2), "ws://%s:%d  or BLE %s",
               ip.c_str(), WS_PORT, ap_name);
    }
    fleet_render_splash(canvas, "BWOC Monitor", line2);
  } else {
    fleet_render(canvas, page, now);
  }
  canvas.pushSprite(0, 0);
}

void handle_touch(uint32_t now) {
  int32_t x = 0, y = 0;
  bool touching = lcd.getTouch(&x, &y);
  if (touching && !touch_held && (now - touch_release) >= TOUCH_DEBOUNCE_MS) {
    const char* region = "body:page-flip";
    if (y < HEADER_H) {
      region = "header:source";
      cloud_cycle_source_pref();  // tap the header → switch data source
    } else if (page == FLEET_PAGE_SETTINGS) {
      static const char* kBtn[] = {"none", "bri-", "bri+", "scan", "source", "mode"};
      SettingsAction a = fleet_settings_hit(x, y);  // tap a Settings button
      region = kBtn[a];
      switch (a) {
        case SA_BRIGHT_DOWN: display_set_brightness((int)g_brightness - 20); break;
        case SA_BRIGHT_UP:   display_set_brightness((int)g_brightness + 20); break;
        case SA_WIFI_SCAN:   wifi_apply(4); break;
        case SA_SOURCE:      cloud_cycle_source_pref(); break;
        case SA_WIFI_MODE:   // cycle STA → AP → BOTH (skip OFF)
          wifi_set_mode(wifi_get_mode() >= WIFI_M_BOTH ? WIFI_M_STA
                                                       : wifi_get_mode() + 1);
          break;
        default:             page = (page + 1) % FLEET_PAGE_COUNT; break;  // empty area
      }
    } else if ((page == FLEET_PAGE_OVERVIEW || page == FLEET_PAGE_AGENTS) &&
               fleet_chat_hit(x, y)) {
      region = "chat-button";
      page = FLEET_PAGE_FACE;                  // "CHAT >" → chat-stream view
    } else if (page == FLEET_PAGE_AGENTS && fleet_agents_can_scroll() &&
               fleet_listmore_hit(x, y)) {
      region = "scroll";
      fleet_agents_scroll();                   // page the agent list (wraps)
    } else {
      page = (page + 1) % FLEET_PAGE_COUNT;    // tap the body → flip page
    }
    // Diagnostic: report tap coordinate + resolved region over the USB
    // console so touch-vs-render alignment can be verified from the host.
    Serial.printf("!!TOUCH x=%ld y=%ld page=%d -> %s\n",
                  (long)x, (long)y, page, region);
    dirty = true;
  }
  if (!touching && touch_held) touch_release = now;
  touch_held = touching;
}

}  // namespace

uint8_t display_brightness() { return g_brightness; }

void display_set_brightness(int v) {
  if (v < BRIGHTNESS_MIN) v = BRIGHTNESS_MIN;
  if (v > 255) v = 255;
  g_brightness = (uint8_t)v;
  lcd.setBrightness(g_brightness);
  Preferences p;
  p.begin("bwoc-disp", /*readonly=*/false);
  p.putUChar("bri", g_brightness);
  p.end();
}

void setup() {
  // Enlarge the USB-CDC RX buffer (default 256 B) so a full fleet snapshot
  // (~1–2 KB) buffers in one burst without the loop having to keep up
  // byte-for-byte — otherwise long FLEET lines truncate to bad JSON. Must
  // be set before begin().
  Serial.setRxBufferSize(4096);
  Serial.begin(115200);
  delay(50);
  Serial.println("[bwoc-monitor] boot");

  lcd.init();
  lcd.setRotation(LCD_ROTATION);
  {  // restore the saved backlight (Settings page persists it)
    Preferences p;
    p.begin("bwoc-disp", /*readonly=*/true);
    g_brightness = p.getUChar("bri", LCD_BRIGHTNESS);
    p.end();
  }
  lcd.setBrightness(g_brightness);

  canvas.setPsram(true);
  canvas.setColorDepth(16);
  have_canvas = canvas.createSprite(lcd.width(), lcd.height()) != nullptr;
  if (!have_canvas) Serial.println("[bwoc-monitor] WARN: sprite alloc failed");

  uint64_t efuse = ESP.getEfuseMac();
  snprintf(ap_name, sizeof(ap_name), "BWOC-%02X%02X",
           (uint8_t)(efuse >> 32), (uint8_t)(efuse >> 40));

  fleet_render_splash(canvas, "BWOC Monitor", "starting…");
  canvas.pushSprite(0, 0);

  wifi_init(ap_name);
  http_init();
  ws_init();
  ble_init(ap_name);
  usb_init();
  cloud_init(ap_name);
  face_init();

  Serial.printf("[bwoc-monitor] %dx%d, touch=on, ws=:%d, ble=%s, usb=on\n",
                lcd.width(), lcd.height(), WS_PORT, ap_name);
  paint(millis());
}

void loop() {
  const uint32_t now = millis();

  wifi_tick();
  // Mirror Wi-Fi provisioning state to the BLE characteristics and the USB
  // console so a host sees connect progress + scan results on either link.
  if (wifi_status_consume_change()) {
    ble_publish_wifi_status(wifi_status_string());
    usb_emit_wifi_status(wifi_status_string());
  }
  if (wifi_scan_result_consume_change()) {
    ble_publish_wifi_scan(wifi_scan_result());
    usb_emit_wifi_scan(wifi_scan_result());
  }
  http_tick();
  ws_tick();
  usb_tick();
  cloud_tick();

  if (ws_take_fleet_dirty() || usb_take_fleet_dirty() || cloud_take_fleet_dirty())
    dirty = true;

  // Screen-server mode: a FACE/SAY command pulls the panel to the face page.
  if (face_take_activate()) {
    page  = FLEET_PAGE_FACE;
    dirty = true;
  }
  // Animate the face (blink / mouth) while it is showing.
  if (page == FLEET_PAGE_FACE && face_take_dirty()) dirty = true;

  // Keep the Settings page live — it shows wifi/cloud/source/USB state that
  // changes asynchronously, so refresh ~1 Hz while it is the active page
  // (otherwise it only repaints on a tap and shows stale status).
  static uint32_t last_settings_ms = 0;
  if (page == FLEET_PAGE_SETTINGS && (now - last_settings_ms) > 1000) {
    last_settings_ms = now;
    dirty = true;
  }

  handle_touch(now);

  bool stale_now = fleet_data().valid &&
                   (now - fleet_data().updated_ms) > FLEET_STALE_MS;
  bool link_now  = any_link();
  bool link_flip = !fleet_data().valid && link_now != last_link;

  if (dirty || stale_now != last_stale || link_flip) {
    last_stale = stale_now;
    last_link  = link_now;
    dirty      = false;
    paint(now);
  }

  delay(5);
}
