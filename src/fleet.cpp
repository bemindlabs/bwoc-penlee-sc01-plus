// BWOC fleet dashboard — see include/fleet.h.

#include <Arduino.h>
#include <ArduinoJson.h>
#include <WiFi.h>
#include <cmath>
#include <cstring>

#include "cloud.h"
#include "config.h"
#include "display.h"
#include "fleet.h"
#include "usb.h"
#include "wifi_provision.h"

namespace {

// Palette (RGB565), matched to the desktop BWOC Monitor theme.
constexpr uint16_t C_BG      = 0x0882;  // #0d1117
constexpr uint16_t C_PANEL   = 0x10C4;  // #161b22
constexpr uint16_t C_BORDER  = 0x2104;  // #2a313a-ish
constexpr uint16_t C_TEXT    = 0xDF1D;  // #d9e0e8
constexpr uint16_t C_MUTED   = 0x7C32;  // #7d8794
constexpr uint16_t C_OK      = 0x3DCA;  // #3fb950
constexpr uint16_t C_WARN    = 0xD4C4;  // #d29922
constexpr uint16_t C_INFO    = 0x5D3F;  // #58a6ff
constexpr uint16_t C_ERR     = 0xFA89;  // #f85149
constexpr uint16_t C_ACCENT  = 0x6D5F;  // #6ea8fe
constexpr uint16_t C_LOTUS      = 0xFB74;  // #ff6fa5
constexpr uint16_t C_LOTUS_H    = 0xFE9C;  // #ffd0e4
constexpr uint16_t C_LOTUS_BACK = 0xFDD9;  // #ffb9c8 light pink (outer petals)
constexpr uint16_t C_LOTUS_FRNT = 0xEB6F;  // #ef6e7d coral (centre bloom)
constexpr uint16_t C_LEAF       = 0xA714;  // #a7e0a0 green (base leaves)

FleetData g_data = {};

uint16_t level_color(FleetLevel l) {
  switch (l) {
    case LVL_OK:   return C_OK;
    case LVL_WARN: return C_WARN;
    default:       return C_INFO;
  }
}

uint16_t status_color(const char* s) {
  if (!strcmp(s, "active"))  return C_OK;
  if (!strcmp(s, "retired")) return C_ERR;
  return C_MUTED;  // stopped / unknown
}

void copy_str(char* dst, size_t cap, const char* src) {
  if (!src) { dst[0] = 0; return; }
  strncpy(dst, src, cap - 1);
  dst[cap - 1] = 0;
}

FleetLevel parse_level(const char* s) {
  if (s && !strcmp(s, "ok"))   return LVL_OK;
  if (s && !strcmp(s, "warn")) return LVL_WARN;
  return LVL_INFO;
}

// --- lotus logo -----------------------------------------------------------
// Stylised ดอกบัว: a fan of pointed petals over a small base, drawn from
// the back petals forward so the centre petal sits on top.

void draw_petal(lgfx::LGFX_Sprite& lcd, float cx, float cy, float angle_deg,
                float len, float half_w, uint16_t color) {
  float r  = angle_deg * 3.14159265f / 180.0f;
  float sx = sinf(r), cxv = cosf(r);
  float tipx = cx + len * sx;
  float tipy = cy - len * cxv;
  // Base edge is perpendicular to the petal's axis.
  float bx = cxv * half_w, by = sx * half_w;
  lcd.fillTriangle(cx + bx, cy + by, cx - bx, cy - by, tipx, tipy, color);
}

void draw_lotus(lgfx::LGFX_Sprite& lcd, int cx, int cy_base, int h) {
  float L = (float)h;
  // Two green leaves at the base, drawn first (behind), pointing
  // down-and-outward.
  draw_petal(lcd, cx, cy_base, -118, L * 0.55f, L * 0.16f, C_LEAF);
  draw_petal(lcd, cx, cy_base,  118, L * 0.55f, L * 0.16f, C_LEAF);
  // Back fan of light-pink petals, widest at the bottom.
  draw_petal(lcd, cx, cy_base, -75, L * 0.80f, L * 0.20f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base,  75, L * 0.80f, L * 0.20f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base, -48, L * 0.92f, L * 0.19f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base,  48, L * 0.92f, L * 0.19f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base, -24, L * 1.02f, L * 0.17f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base,  24, L * 1.02f, L * 0.17f, C_LOTUS_BACK);
  draw_petal(lcd, cx, cy_base,   0, L * 1.08f, L * 0.16f, C_LOTUS_H);
  // Front coral bloom on top.
  draw_petal(lcd, cx, cy_base, -28, L * 0.64f, L * 0.18f, C_LOTUS_FRNT);
  draw_petal(lcd, cx, cy_base,  28, L * 0.64f, L * 0.18f, C_LOTUS_FRNT);
  draw_petal(lcd, cx, cy_base,   0, L * 0.72f, L * 0.15f, C_LOTUS);
}

// --- small widgets --------------------------------------------------------

void draw_panel(lgfx::LGFX_Sprite& lcd, int x, int y, int w, int h) {
  lcd.fillRoundRect(x, y, w, h, 6, C_PANEL);
  lcd.drawRoundRect(x, y, w, h, 6, C_BORDER);
}

void draw_stat(lgfx::LGFX_Sprite& lcd, int x, int y, int w, int h,
               const char* num, const char* lbl, uint16_t num_color) {
  draw_panel(lcd, x, y, w, h);
  lcd.setTextDatum(textdatum_t::middle_center);
  lcd.setTextColor(num_color, C_PANEL);
  lcd.setTextSize(3);
  lcd.drawString(num, x + w / 2, y + h / 2 - 6);
  lcd.setTextColor(C_MUTED, C_PANEL);
  lcd.setTextSize(1);
  lcd.drawString(lbl, x + w / 2, y + h - 10);
}

// Classic Wi-Fi glyph: a dot with up to three arcs fanning upward. The
// first `lit` arcs use `color` (signal strength); the rest are drawn faint.
// LovyanGFX angles run 0°=East … 270°=North, so 225..315 is an upward fan.
void draw_wifi_glyph(lgfx::LGFX_Sprite& lcd, int cx, int cy, uint16_t color,
                     int lit) {
  static const struct { int r0, r1; } arc[3] = {{3, 4}, {6, 7}, {9, 10}};
  for (int i = 0; i < 3; ++i) {
    lcd.fillArc(cx, cy, arc[i].r0, arc[i].r1, 225, 315,
                i < lit ? color : C_BORDER);
  }
  lcd.fillCircle(cx, cy, 1, lit > 0 ? color : C_BORDER);
}

// Resolve the current Wi-Fi state into a glyph color, signal-bar count, and
// a short status/IP line for the header.
void wifi_header_status(uint16_t& color, int& bars, char* line, size_t cap) {
  WifiStatusKind kind = wifi_status_kind();
  uint8_t mode = wifi_get_mode();
  bool ap_up = (mode == WIFI_M_AP || mode == WIFI_M_BOTH) &&
               WiFi.softAPIP() != IPAddress(0, 0, 0, 0);

  if (kind == WIFI_CONNECTED && WiFi.status() == WL_CONNECTED) {
    long rssi = WiFi.RSSI();
    bars  = rssi >= -60 ? 3 : (rssi >= -72 ? 2 : 1);
    color = C_OK;
    snprintf(line, cap, "%s", WiFi.localIP().toString().c_str());
  } else if (kind == WIFI_CONNECTING || kind == WIFI_SCANNING) {
    bars  = 1;
    color = C_WARN;
    snprintf(line, cap, "connecting...");
  } else if (ap_up) {
    bars  = 2;
    color = C_INFO;
    snprintf(line, cap, "AP %s", WiFi.softAPIP().toString().c_str());
  } else {
    bars  = 0;
    color = C_MUTED;
    snprintf(line, cap, "offline");
  }
}

void draw_header(lgfx::LGFX_Sprite& lcd, uint32_t now_ms) {
  lcd.fillRect(0, 0, lcd.width(), 40, C_PANEL);
  lcd.drawFastHLine(0, 40, lcd.width(), C_BORDER);
  draw_lotus(lcd, 22, 30, 15);
  lcd.setTextDatum(textdatum_t::top_left);
  lcd.setTextColor(C_TEXT, C_PANEL);
  lcd.setTextSize(2);
  lcd.drawString("BWOC Monitor", 44, 6);
  lcd.setTextColor(C_MUTED, C_PANEL);
  lcd.setTextSize(1);
  lcd.drawString(g_data.valid ? g_data.summary : "waiting for host push",
                 44, 26);

  const int W = lcd.width();

  // Freshness dot, far top-right: green if fresh, red once stale.
  bool stale = g_data.valid &&
               (now_ms - g_data.updated_ms) > FLEET_STALE_MS;
  uint16_t dot = !g_data.valid ? C_MUTED : (stale ? C_ERR : C_OK);
  lcd.fillCircle(W - 11, 12, 5, dot);

  // Wi-Fi status: glyph (strength + color) on the top row, IP/status text
  // right-aligned on the second row.
  uint16_t wifi_col;
  int      bars;
  char     wifi_line[32];
  wifi_header_status(wifi_col, bars, wifi_line, sizeof(wifi_line));
  draw_wifi_glyph(lcd, W - 34, 16, wifi_col, bars);
  lcd.setTextDatum(textdatum_t::top_right);
  lcd.setTextColor(wifi_col, C_PANEL);
  lcd.setTextSize(1);
  lcd.drawString(wifi_line, W - 8, 26);

  // Source-policy pill, centered — tap the header to cycle AUTO/USB/CLOUD.
  uint8_t  pref = cloud_source_pref();
  uint16_t src_col =
      pref == SRC_USB ? C_OK : (pref == SRC_CLOUD ? C_INFO : C_ACCENT);
  char src[16];
  snprintf(src, sizeof(src), "SRC %s", cloud_source_pref_name());
  int sw = (int)strlen(src) * 6 + 12;
  int sx = (W - sw) / 2;
  lcd.fillRoundRect(sx, 4, sw, 15, 4, C_BG);
  lcd.drawRoundRect(sx, 4, sw, 15, 4, src_col);
  lcd.setTextDatum(textdatum_t::middle_center);
  lcd.setTextColor(src_col, C_BG);
  lcd.setTextSize(1);
  lcd.drawString(src, W / 2, 12);
}

// --- settings page (page 2) -----------------------------------------------

int s_width  = 480;  // last rendered panel size, for off-render hit-testing
int s_height = 320;

// Agents-page scroll state (paged list).
int g_agent_offset = 0;   // first agent index shown
int g_agent_shown  = 0;   // how many rows fit last render
int g_agent_total  = 0;   // total agents last render

// "CHAT >" shortcut button (bottom-right of the dashboard) → face/chat stream.
void chat_btn_rect(int W, int H, int& x, int& y, int& w, int& h) {
  w = 70; h = 22; x = W - w - 6; y = H - h - 6;
}
void draw_chat_button(lgfx::LGFX_Sprite& lcd) {
  int x, y, w, h;
  chat_btn_rect(lcd.width(), lcd.height(), x, y, w, h);
  lcd.fillRoundRect(x, y, w, h, 6, C_ACCENT);
  lcd.setTextDatum(textdatum_t::middle_center);
  lcd.setTextColor(C_BG, C_ACCENT);
  lcd.setTextSize(1);
  lcd.drawString("CHAT >", x + w / 2, y + h / 2);
}

const SettingsAction SETTINGS_ACTIONS[5] = {
    SA_BRIGHT_DOWN, SA_BRIGHT_UP, SA_WIFI_SCAN, SA_SOURCE, SA_WIFI_MODE};
const char* const SETTINGS_LABELS[5] = {"Bri -", "Bri +", "Scan", "Source", "Mode"};

void settings_btn_rect(int W, int i, int& x, int& y, int& w, int& h) {
  // Sit a little off the bottom edge: the FT6336U saturates its Y reading
  // near y=319, so buttons flush to the edge get missed (taps read 319).
  const int n = 5, pad = 6, by = 274, bh = 30;
  w = (W - pad * (n + 1)) / n;
  h = bh;
  x = pad + i * (w + pad);
  y = by;
}

void draw_settings(lgfx::LGFX_Sprite& lcd) {
  const int W = lcd.width();
  lcd.setTextSize(1);
  lcd.setTextDatum(textdatum_t::top_left);
  lcd.setTextColor(C_MUTED, C_BG);
  lcd.drawString("SETTINGS", 8, HEADER_H + 6);

  int  y = HEADER_H + 24;
  char buf[96];
  auto row = [&](const char* k, const char* v, uint16_t vc) {
    lcd.setTextColor(C_MUTED, C_BG);
    lcd.drawString(k, 8, y);
    lcd.setTextColor(vc, C_BG);
    lcd.drawString(v, 92, y);
    y += 18;
  };

  row("WiFi", wifi_status_string(), C_TEXT);
  const char* ssid = wifi_current_ssid();
  row("SSID", ssid[0] ? ssid : "-", C_TEXT);
  snprintf(buf, sizeof(buf), "STA %s   AP %s",
           WiFi.localIP().toString().c_str(),
           WiFi.softAPIP().toString().c_str());
  row("IP", buf, C_TEXT);
  snprintf(buf, sizeof(buf), "%s  %s",
           cloud_mode() == 1 ? "mqtt" : (cloud_mode() == 2 ? "pull" : "off"),
           cloud_status_string());
  row("Cloud", buf, C_TEXT);
  snprintf(buf, sizeof(buf), "%s   USB-active:%s",
           cloud_source_pref_name(), usb_is_active() ? "yes" : "no");
  row("Source", buf, C_ACCENT);
  snprintf(buf, sizeof(buf), "%u", display_brightness());
  row("Bright", buf, C_TEXT);

  // Action buttons along the bottom.
  for (int i = 0; i < 5; ++i) {
    int x, by, w, h;
    settings_btn_rect(W, i, x, by, w, h);
    lcd.drawRoundRect(x, by, w, h, 4, C_BORDER);
    lcd.setTextDatum(textdatum_t::middle_center);
    lcd.setTextColor(C_TEXT, C_BG);
    lcd.drawString(SETTINGS_LABELS[i], x + w / 2, by + h / 2);
  }
}

}  // namespace

SettingsAction fleet_settings_hit(int x, int y) {
  // The button row is the bottom-most UI, and the FT6336U's Y reading near
  // the bottom edge is noisy (taps on a button can read 270…319). So match
  // by X column and a forgiving lower band (anything from just above the
  // button to the screen bottom) rather than the exact drawn rectangle.
  for (int i = 0; i < 5; ++i) {
    int bx, by, w, h;
    settings_btn_rect(s_width, i, bx, by, w, h);
    if (x >= bx && x < bx + w && y >= by - 10) return SETTINGS_ACTIONS[i];
  }
  return SA_NONE;
}

bool fleet_chat_hit(int x, int y) {
  int bx, by, w, h;
  chat_btn_rect(s_width, s_height, bx, by, w, h);
  return x >= bx - 6 && x < bx + w + 6 && y >= by - 8;  // forgiving bottom band
}

bool fleet_agents_can_scroll() { return g_agent_total > g_agent_shown; }

// Scroll footer = bottom-left band (left half), distinct from the CHAT button
// on the bottom-right.
bool fleet_listmore_hit(int x, int y) {
  return y >= s_height - 34 && x < s_width / 2;
}

void fleet_agents_scroll() {
  g_agent_offset += g_agent_shown;            // next page
  if (g_agent_offset >= g_agent_total) g_agent_offset = 0;  // wrap to top
}

bool fleet_ingest(const char* json, uint32_t now_ms) {
  JsonDocument doc;
  DeserializationError err = deserializeJson(doc, json);
  if (err) {
    Serial.printf("[fleet] json error: %s\n", err.c_str());
    return false;
  }

  FleetData d = {};
  JsonObject counts = doc["counts"].as<JsonObject>();
  d.total    = counts["agents"]   | 0;
  d.active   = counts["active"]   | 0;
  d.running  = counts["running"]  | 0;
  d.sessions = counts["sessions"] | 0;
  d.inbox    = counts["inbox"]    | 0;
  copy_str(d.summary, sizeof(d.summary), doc["summary"] | "");

  for (JsonObject s : doc["signals"].as<JsonArray>()) {
    if (d.signal_count >= FLEET_MAX_SIGNALS) break;
    FleetSignal& sig = d.signals[d.signal_count++];
    sig.level = parse_level(s["level"] | "info");
    copy_str(sig.title, sizeof(sig.title), s["title"] | "");
  }

  for (JsonObject a : doc["agents"].as<JsonArray>()) {
    if (d.agent_count >= FLEET_MAX_AGENTS) break;
    FleetAgent& ag = d.agents[d.agent_count++];
    copy_str(ag.id, sizeof(ag.id), a["id"] | "");
    copy_str(ag.status, sizeof(ag.status), a["status"] | "");
    ag.running = a["running"] | false;
    ag.inbox   = a["inbox"]   | 0;
  }

  d.updated_ms = now_ms;
  d.valid      = true;
  g_data       = d;
  Serial.printf("[fleet] ingest ok: %d agents, %d signals, %d sessions\n",
                d.agent_count, d.signal_count, d.sessions);
  return true;
}

const FleetData& fleet_data() { return g_data; }

void fleet_render_splash(lgfx::LGFX_Sprite& lcd, const char* line1,
                         const char* line2) {
  lcd.fillScreen(C_BG);
  int cx = lcd.width() / 2;
  draw_lotus(lcd, cx, lcd.height() / 2 - 18, 40);
  lcd.setTextDatum(textdatum_t::middle_center);
  lcd.setTextColor(C_TEXT, C_BG);
  lcd.setTextSize(2);
  lcd.drawString(line1, cx, lcd.height() / 2 + 48);
  lcd.setTextColor(C_MUTED, C_BG);
  lcd.setTextSize(1);
  lcd.drawString(line2, cx, lcd.height() / 2 + 74);
}

void fleet_render(lgfx::LGFX_Sprite& lcd, int page, uint32_t now_ms) {
  const FleetData& d = g_data;
  const int W = lcd.width();
  s_width = W;  // remember for the off-render hit-tests
  s_height = lcd.height();

  lcd.fillScreen(C_BG);
  draw_header(lcd, now_ms);

  // Settings is reachable regardless of whether a snapshot has arrived.
  if (page == FLEET_PAGE_SETTINGS) {
    draw_settings(lcd);
    return;
  }

  if (!d.valid) {
    lcd.setTextDatum(textdatum_t::middle_center);
    lcd.setTextColor(C_MUTED, C_BG);
    lcd.setTextSize(1);
    lcd.drawString("No fleet data yet.", W / 2, 180);
    lcd.drawString("Push a snapshot (WS/USB/BLE/MQTT).", W / 2, 200);
    return;
  }

  // Stat row — 5 cards across.
  const int pad = 6, top = 46;
  const int cw = (W - pad * 6) / 5, ch = 50;
  char buf[16];
  int x = pad;
  auto card = [&](int v, const char* lbl, uint16_t col) {
    snprintf(buf, sizeof(buf), "%d", v);
    draw_stat(lcd, x, top, cw, ch, buf, lbl, col);
    x += cw + pad;
  };
  card(d.total,    "agents",   C_TEXT);
  card(d.active,   "active",   C_OK);
  card(d.running,  "running",  d.running ? C_OK : C_MUTED);
  card(d.sessions, "sessions", C_ACCENT);
  card((int)d.inbox, "inbox",  d.inbox ? C_WARN : C_MUTED);

  if (page == 0) {
    // Fleet-health signals.
    int y = top + ch + 8;
    lcd.setTextDatum(textdatum_t::top_left);
    lcd.setTextColor(C_MUTED, C_BG);
    lcd.setTextSize(1);
    lcd.drawString("FLEET HEALTH", pad, y);
    y += 14;
    const int y_limit = lcd.height() - 30;  // leave room for the CHAT button
    for (int i = 0; i < d.signal_count; ++i) {
      if (y > y_limit) {  // overflow → show how many didn't fit
        char more[24];
        snprintf(more, sizeof(more), "+%d more", d.signal_count - i);
        lcd.setTextDatum(textdatum_t::top_left);
        lcd.setTextColor(C_MUTED, C_BG);
        lcd.drawString(more, pad, y);
        break;
      }
      const FleetSignal& s = d.signals[i];
      lcd.fillCircle(pad + 5, y + 6, 4, level_color(s.level));
      lcd.setTextDatum(textdatum_t::top_left);
      lcd.setTextColor(C_TEXT, C_BG);
      lcd.drawString(s.title, pad + 16, y + 2);
      y += 18;
    }
  } else {
    // Agent list.
    int y = top + ch + 8;
    lcd.setTextDatum(textdatum_t::top_left);
    lcd.setTextColor(C_MUTED, C_BG);
    lcd.setTextSize(1);
    lcd.drawString("AGENTS", pad, y);
    lcd.setTextDatum(textdatum_t::top_right);
    lcd.drawString("inbox", W - pad, y);
    y += 14;
    const int y_limit = lcd.height() - 30;  // leave room for footer + CHAT button
    g_agent_total = d.agent_count;
    if (g_agent_offset >= d.agent_count) g_agent_offset = 0;  // clamp if data shrank
    int i = g_agent_offset, drawn = 0;
    for (; i < d.agent_count && y <= y_limit; ++i, ++drawn) {
      const FleetAgent& a = d.agents[i];
      lcd.fillCircle(pad + 4, y + 6, 3, a.running ? C_OK : C_BORDER);
      lcd.setTextDatum(textdatum_t::top_left);
      lcd.setTextColor(C_TEXT, C_BG);
      lcd.drawString(a.id, pad + 14, y + 2);
      uint16_t sc = status_color(a.status);
      int pw = strlen(a.status) * 6 + 10;
      int px = W - pad - 44 - pw;
      lcd.drawRoundRect(px, y, pw, 14, 4, sc);
      lcd.setTextDatum(textdatum_t::middle_center);
      lcd.setTextColor(sc, C_BG);
      lcd.drawString(a.status, px + pw / 2, y + 7);
      snprintf(buf, sizeof(buf), "%u", (unsigned)a.inbox);
      lcd.setTextDatum(textdatum_t::top_right);
      lcd.setTextColor(a.inbox ? C_WARN : C_MUTED, C_BG);
      lcd.drawString(buf, W - pad, y + 2);
      y += 18;
    }
    g_agent_shown = drawn;
    // Scroll footer (bottom-left) — tap to page through the list, wraps.
    if (d.agent_count > drawn) {
      char foot[28];
      snprintf(foot, sizeof(foot), "%d-%d/%d  tap >>",
               g_agent_offset + 1, g_agent_offset + drawn, d.agent_count);
      lcd.setTextDatum(textdatum_t::top_left);
      lcd.setTextColor(C_ACCENT, C_BG);
      lcd.drawString(foot, pad, lcd.height() - 26);
    }
  }

  // Stale banner.
  if ((now_ms - d.updated_ms) > FLEET_STALE_MS) {
    int bh = 16;
    lcd.fillRect(0, lcd.height() - bh, W, bh, C_ERR);
    lcd.setTextDatum(textdatum_t::middle_center);
    lcd.setTextColor(C_BG, C_ERR);
    lcd.setTextSize(1);
    lcd.drawString("STALE — no update from host", W / 2, lcd.height() - bh / 2);
  }

  // "CHAT >" shortcut into the face/chat-stream page (drawn last = on top).
  draw_chat_button(lcd);
}
