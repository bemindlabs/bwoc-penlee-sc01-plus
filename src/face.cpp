// Screen-server mode — robot face + streaming activity log. See include/face.h.

#include <Arduino.h>
#include <cstring>
#include <strings.h>  // strncasecmp

#include "face.h"

namespace {

// Palette (RGB565) — warm, friendly robot.
constexpr uint16_t C_BG    = 0x10A3;  // soft dark navy
constexpr uint16_t C_EYE   = 0x5EFF;  // bright friendly cyan (eyeball)
constexpr uint16_t C_PUPIL = 0x10A3;  // pupil = bg, so the eye reads glossy
constexpr uint16_t C_GLINT = 0xFFFF;  // white highlight sparkle
constexpr uint16_t C_MOUTH = 0x6EFF;  // soft cyan-blue smile
constexpr uint16_t C_CHEEK = 0xFC30;  // warm peachy-pink blush
constexpr uint16_t C_DROP  = 0x8E7F;  // light-blue sweat drop (error)
constexpr uint16_t C_ERR   = 0xFD0A;  // gentle coral (not alarming red)
constexpr uint16_t C_EYE2  = 0x3DDD;  // dim cyan (coding glyph)
constexpr uint16_t C_HEART = 0xFB52;  // warm pink (love eyes)
constexpr uint16_t C_SHADE = 0x18E3;  // near-black (sunglasses)
constexpr uint16_t C_SHINE = 0xFFFF;  // white (lens reflection)
constexpr uint16_t C_TXT   = 0xCE79;  // light grey
constexpr uint16_t C_DIM   = 0x52AA;  // muted
constexpr uint16_t C_DIV   = 0x2965;  // divider

FaceExpr g_expr          = FACE_IDLE;
bool     g_content_dirty = true;
bool     g_activate      = false;
uint32_t g_last_say      = 0;
char     g_agent[32]     = "";   // current agent name shown on the nameplate

// Streaming text ring buffer (newest at the bottom).
constexpr int LINES    = 7;
constexpr int LINE_LEN = 56;
char g_lines[LINES][LINE_LEN] = {{0}};
int  g_count = 0;  // number of valid lines (saturates at LINES)

// Last animation phase we reported as needing a repaint.
int g_last_blink  = -1;
int g_last_mouth  = -1;
int g_last_cursor = -1;

bool is_blinking(uint32_t now) { return (now % 4200) < 170; }       // ~170ms / 4.2s
bool talk_active(uint32_t now) { return (now - g_last_say) < 1400; }
int  mouth_phase(uint32_t now) { return talk_active(now) ? (int)((now / 150) % 2) : 0; }
int  cursor_phase(uint32_t now) { return (int)((now / 500) % 2); }  // coding cursor
int  g_last_scan = 0;
int  scan_dx(uint32_t now) {                       // -40…+40 triangle sweep
  int t = (int)((now / 11) % 160);
  return (t < 80 ? t : 160 - t) - 40;
}

// --- drawing ---------------------------------------------------------------

int s_scan_dx = 0;  // current scan pupil offset, set per-frame in face_render

void draw_heart(lgfx::LGFX_Sprite& g, int cx, int cy, int r, uint16_t col) {
  g.fillCircle(cx - r / 2, cy - r / 3, r / 2 + 1, col);
  g.fillCircle(cx + r / 2, cy - r / 3, r / 2 + 1, col);
  g.fillTriangle(cx - r, cy - r / 5, cx + r, cy - r / 5, cx, cy + r, col);
}

// A friendly glossy eye: big bright eyeball, soft pupil, white sparkle.
// `side` is -1 for the left eye, +1 for the right (used by wink).
void draw_eye(lgfx::LGFX_Sprite& g, int cx, int cy, FaceExpr e, bool blink,
              int side) {
  const int R = 42;

  // Happy / wink-side / blink → a cheerful ∩ arch (^).
  if (e == FACE_HAPPY || (e == FACE_WINK && side > 0) ||
      (blink && e != FACE_ERROR && e != FACE_BUSY && e != FACE_SLEEP &&
       e != FACE_SAD)) {
    g.fillArc(cx, cy + 10, R - 12, R, 200, 340, C_EYE);
    return;
  }

  if (e == FACE_SLEEP) {  // closed, relaxed ‿ curve
    g.fillArc(cx, cy - 6, R - 12, R - 4, 20, 160, C_EYE);
    return;
  }

  if (e == FACE_ERROR || e == FACE_SAD) {  // worried / sad: pupil low + droop lid
    g.fillCircle(cx, cy + 3, R - 8, C_EYE);
    g.fillCircle(cx, cy + 14, (R - 8) / 2, C_PUPIL);
    g.fillCircle(cx - 6, cy + 8, 5, C_GLINT);
    // slanted upper lid — inner corner higher = a sad/worried brow
    g.fillTriangle(cx - R, cy - R, cx + R, cy - R,
                   cx + (side >= 0 ? -R : R), cy - 2, C_BG);
    return;
  }

  if (e == FACE_BUSY) {   // sleepy/working half-lidded eye
    g.fillArc(cx, cy, R - 10, R, 200, 340, C_EYE);
    g.fillRoundRect(cx - (R - 6), cy, 2 * (R - 6), 8, 4, C_EYE);
    return;
  }

  // round glossy eye with a movable pupil (idle/think/talk/coding/scan/wow/…)
  int er = (e == FACE_WOW) ? R + 5 : R;
  g.fillCircle(cx, cy, er, C_EYE);
  int px = 0, py = 0, pr = (e == FACE_WOW) ? 12 : R / 2;
  if (e == FACE_THINK)       { px = 13; py = -15; }  // glance up
  else if (e == FACE_CODING) { py = 16; }            // focus down on the keys
  else if (e == FACE_SCAN)   { px = s_scan_dx; }     // sweep side to side
  g.fillCircle(cx + px, cy + py, pr, C_PUPIL);
  g.fillCircle(cx + px - 9, cy + py - 9, 7, C_GLINT);  // sparkle
}

void draw_mouth(lgfx::LGFX_Sprite& g, int cx, int cy, FaceExpr e, int phase) {
  switch (e) {
    case FACE_HAPPY:  // big happy smile ∪
      g.fillArc(cx, cy - 14, 28, 36, 20, 160, C_MOUTH);
      break;
    case FACE_ERROR:  // small soft frown ∩
      g.fillArc(cx, cy + 20, 22, 28, 205, 335, C_ERR);
      break;
    case FACE_TALK:   // chatty — open ‘o’ ↔ small smile
      if (phase) g.fillCircle(cx, cy, 13, C_MOUTH);
      else       g.fillArc(cx, cy - 6, 16, 22, 25, 155, C_MOUTH);
      break;
    case FACE_BUSY:   // little ‘o’ humming
      g.fillCircle(cx, cy, 9, C_MOUTH);
      break;
    case FACE_SAD:    // soft frown ∩
      g.fillArc(cx, cy + 20, 20, 26, 205, 335, C_MOUTH);
      break;
    case FACE_WOW:    // surprised — big open mouth
      g.fillCircle(cx, cy + 2, 18, C_MOUTH);
      break;
    case FACE_LOVE:   // delighted open smile
      g.fillArc(cx, cy - 12, 24, 32, 18, 162, C_MOUTH);
      break;
    case FACE_COOL:   // confident smirk (offset smile)
      g.fillArc(cx + 8, cy - 6, 18, 24, 35, 150, C_MOUTH);
      break;
    case FACE_SLEEP:  // tiny relaxed mouth
      g.fillRoundRect(cx - 8, cy - 2, 16, 5, 2, C_MOUTH);
      break;
    default:          // idle / think / coding / wink / scan — little smile ∪
      g.fillArc(cx, cy - 4, 18, 24, 30, 150, C_MOUTH);
      break;
  }
}

void draw_text(lgfx::LGFX_Sprite& g, int W, int H) {
  const int y0 = 214;
  g.drawFastHLine(0, y0 - 6, W, C_DIV);
  g.setTextDatum(textdatum_t::top_left);
  g.setTextSize(1);
  g.setTextColor(C_DIM, C_BG);
  g.drawString("AGENT ACTIVITY", 10, y0 - 18);
  int y = y0;
  for (int i = 0; i < g_count; ++i) {
    bool newest = (i == g_count - 1);
    g.setTextColor(newest ? C_TXT : C_DIM, C_BG);
    g.drawString(g_lines[i], 10, y);
    y += 14;
  }
}

bool is_word_char(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

// Match `kw` against `text` at a word boundary (the keyword must begin a
// word, so "run" won't fire on "trunk"). When `whole` is set the keyword
// must also END a word — used to stop the "code" stem matching "codebase".
bool kw_match(const char* text, const char* kw, bool whole) {
  size_t kl = strlen(kw);
  for (const char* p = text; *p; ++p) {
    bool at_start = (p == text) || !is_word_char(*(p - 1));
    if (!at_start) continue;
    if (strncasecmp(p, kw, kl) != 0) continue;
    if (whole && is_word_char(p[kl])) continue;  // longer word → not this one
    return true;
  }
  return false;
}

// Pick a face from keywords in an activity line. First match wins, so the
// table is ordered most-specific/negative first. `whole`=true keywords must
// be a complete word. Falls back to TALK.
FaceExpr detect_expr(const char* t) {
  struct KW { const char* kw; FaceExpr e; bool whole; };
  static const KW K[] = {
    {"error", FACE_ERROR, false}, {"fail", FACE_ERROR, false}, {"panic", FACE_ERROR, false},
    {"refused", FACE_ERROR, false}, {"timeout", FACE_ERROR, false},
    {"exception", FACE_ERROR, false}, {"crash", FACE_ERROR, false}, {"alert", FACE_ERROR, false},
    {"sorry", FACE_SAD, false}, {"unable", FACE_SAD, false}, {"cannot", FACE_SAD, false},
    {"reject", FACE_SAD, false}, {"skip", FACE_SAD, false},
    {"love", FACE_LOVE, false}, {"awesome", FACE_LOVE, false}, {"perfect", FACE_LOVE, false},
    {"beautiful", FACE_LOVE, false}, {"thank", FACE_LOVE, false},
    {"wow", FACE_WOW, false}, {"whoa", FACE_WOW, false}, {"found", FACE_WOW, false},
    {"surprise", FACE_WOW, false}, {"discover", FACE_WOW, false},
    {"success", FACE_HAPPY, false}, {"done", FACE_HAPPY, false}, {"complete", FACE_HAPPY, false},
    {"passed", FACE_HAPPY, false}, {"finished", FACE_HAPPY, false}, {"merged", FACE_HAPPY, false},
    // "code"/"coding" must be whole words so they don't fire on "codebase".
    {"code", FACE_CODING, true}, {"coding", FACE_CODING, true}, {"coded", FACE_CODING, true},
    {"edit", FACE_CODING, false}, {"writ", FACE_CODING, false}, {"implement", FACE_CODING, false},
    {"patch", FACE_CODING, false}, {"refactor", FACE_CODING, false}, {"commit", FACE_CODING, false},
    {"compil", FACE_CODING, false}, {"debug", FACE_CODING, false},
    {"think", FACE_THINK, false}, {"analy", FACE_THINK, false}, {"plan", FACE_THINK, false},
    {"consider", FACE_THINK, false}, {"reason", FACE_THINK, false}, {"review", FACE_THINK, false},
    {"scan", FACE_SCAN, false}, {"search", FACE_SCAN, false}, {"grep", FACE_SCAN, false},
    {"find", FACE_SCAN, false}, {"look", FACE_SCAN, false}, {"explor", FACE_SCAN, false},
    {"hunt", FACE_SCAN, false}, {"audit", FACE_SCAN, false}, {"monitor", FACE_SCAN, false},
    {"build", FACE_BUSY, false}, {"test", FACE_BUSY, false}, {"running", FACE_BUSY, false},
    {"exec", FACE_BUSY, false}, {"install", FACE_BUSY, false}, {"deploy", FACE_BUSY, false},
    {"flash", FACE_BUSY, false},
    {"sleep", FACE_SLEEP, false}, {"idle", FACE_SLEEP, false}, {"waiting", FACE_SLEEP, false},
    {"hello", FACE_WINK, false}, {"ready", FACE_WINK, false},
  };
  for (const auto& k : K) {
    if (kw_match(t, k.kw, k.whole)) return k.e;
  }
  return FACE_TALK;
}

}  // namespace

void face_init() {
  g_expr = FACE_IDLE;
  g_count = 0;
  g_content_dirty = true;
}

bool face_set_expr(const char* word) {
  FaceExpr e;
  if      (!strcasecmp(word, "idle"))  e = FACE_IDLE;
  else if (!strcasecmp(word, "think")) e = FACE_THINK;
  else if (!strcasecmp(word, "talk"))  e = FACE_TALK;
  else if (!strcasecmp(word, "busy"))  e = FACE_BUSY;
  else if (!strcasecmp(word, "coding") || !strcasecmp(word, "code")) e = FACE_CODING;
  else if (!strcasecmp(word, "happy")) e = FACE_HAPPY;
  else if (!strcasecmp(word, "error")) e = FACE_ERROR;
  else if (!strcasecmp(word, "sleep")) e = FACE_SLEEP;
  else if (!strcasecmp(word, "love"))  e = FACE_LOVE;
  else if (!strcasecmp(word, "wink"))  e = FACE_WINK;
  else if (!strcasecmp(word, "sad"))   e = FACE_SAD;
  else if (!strcasecmp(word, "wow") || !strcasecmp(word, "surprised")) e = FACE_WOW;
  else if (!strcasecmp(word, "cool"))  e = FACE_COOL;
  else if (!strcasecmp(word, "scan") || !strcasecmp(word, "search"))   e = FACE_SCAN;
  else return false;
  g_expr = e;
  g_content_dirty = true;
  g_activate = true;
  return true;
}

void face_set_agent(const char* name) {
  strncpy(g_agent, name ? name : "", sizeof(g_agent) - 1);
  g_agent[sizeof(g_agent) - 1] = 0;
  g_content_dirty = true;
  g_activate = true;
}

void face_say(const char* text) {
  if (!text) return;
  if (g_count < LINES) {
    strncpy(g_lines[g_count], text, LINE_LEN - 1);
    g_lines[g_count][LINE_LEN - 1] = 0;
    g_count++;
  } else {
    // scroll up: drop the oldest, append at the bottom
    for (int i = 1; i < LINES; ++i) memcpy(g_lines[i - 1], g_lines[i], LINE_LEN);
    strncpy(g_lines[LINES - 1], text, LINE_LEN - 1);
    g_lines[LINES - 1][LINE_LEN - 1] = 0;
  }
  g_last_say = millis();
  g_expr = detect_expr(text);  // auto-pick the mood from keywords in the line
  g_content_dirty = true;
  g_activate = true;
}

void face_render(lgfx::LGFX_Sprite& g, uint32_t now_ms) {
  const int W = g.width(), H = g.height();
  g.fillScreen(C_BG);

  // Agent nameplate, top-centre.
  if (g_agent[0]) {
    g.setTextDatum(textdatum_t::top_center);
    g.setTextSize(2);
    g.setTextColor(C_EYE, C_BG);
    g.drawString(g_agent, W / 2, 8);
  }

  bool blink = is_blinking(now_ms);
  int  ex    = 96;          // eye half-separation
  int  ey    = 104;         // eye centre y

  // Rosy cheeks for warmth (skip when worried / sad / asleep / wearing shades).
  if (g_expr != FACE_ERROR && g_expr != FACE_SAD && g_expr != FACE_SLEEP &&
      g_expr != FACE_COOL) {
    g.fillCircle(W / 2 - ex - 6, ey + 46, 11, C_CHEEK);
    g.fillCircle(W / 2 + ex + 6, ey + 46, 11, C_CHEEK);
  }

  s_scan_dx = scan_dx(now_ms);

  if (g_expr == FACE_LOVE) {           // heart eyes
    draw_heart(g, W / 2 - ex, ey, 30, C_HEART);
    draw_heart(g, W / 2 + ex, ey, 30, C_HEART);
  } else if (g_expr == FACE_COOL) {    // sunglasses: two lenses + bridge + glint
    const int lw = 78, lh = 50, ly = ey - lh / 2;
    g.fillRoundRect(W / 2 - ex - lw / 2, ly, lw, lh, 14, C_SHADE);
    g.fillRoundRect(W / 2 + ex - lw / 2, ly, lw, lh, 14, C_SHADE);
    g.fillRect(W / 2 - ex + lw / 2 - 4, ey - 4, 2 * ex - lw + 8, 8, C_SHADE);
    g.drawLine(W / 2 - ex - 16, ly + 10, W / 2 - ex, ly + 26, C_SHINE);
    g.drawLine(W / 2 + ex - 16, ly + 10, W / 2 + ex, ly + 26, C_SHINE);
  } else {
    draw_eye(g, W / 2 - ex, ey, g_expr, blink, -1);
    draw_eye(g, W / 2 + ex, ey, g_expr, blink, +1);
  }

  draw_mouth(g, W / 2, 182, g_expr, mouth_phase(now_ms));

  // Sleepy "z z z" drifting up to the side.
  if (g_expr == FACE_SLEEP) {
    g.setTextDatum(textdatum_t::middle_center);
    g.setTextColor(C_DIM, C_BG);
    g.setTextSize(2); g.drawString("z", W / 2 + ex + 30, ey - 28);
    g.setTextSize(1); g.drawString("z", W / 2 + ex + 48, ey - 48);
  }

  // A little sweat drop when something's wrong — friendlier than X eyes.
  if (g_expr == FACE_ERROR) {
    int dx = W / 2 + ex + 34, dy = ey - 18;
    g.fillCircle(dx, dy + 6, 6, C_DROP);
    g.fillTriangle(dx - 6, dy + 6, dx + 6, dy + 6, dx, dy - 7, C_DROP);
  }

  // Coding flourish: a "</>" glyph with a blinking block cursor.
  if (g_expr == FACE_CODING) {
    g.setTextDatum(textdatum_t::middle_center);
    g.setTextSize(2);
    g.setTextColor(C_EYE2, C_BG);
    g.drawString("</>", W / 2 - 10, 158);
    if (cursor_phase(now_ms)) g.fillRect(W / 2 + 22, 150, 11, 17, C_EYE);
  }

  // Expression tag, top-right.
  g.setTextDatum(textdatum_t::top_right);
  g.setTextSize(1);
  g.setTextColor(C_DIM, C_BG);
  g.drawString(face_expr_name(), W - 8, 8);

  draw_text(g, W, H);
}

bool face_take_dirty() {
  uint32_t now = millis();
  int b = is_blinking(now) ? 1 : 0;
  int m = mouth_phase(now);
  int c = (g_expr == FACE_CODING) ? cursor_phase(now) : 0;
  int s = (g_expr == FACE_SCAN) ? scan_dx(now) / 6 : 0;  // coarse buckets
  bool changed = g_content_dirty || b != g_last_blink || m != g_last_mouth ||
                 c != g_last_cursor || s != g_last_scan;
  g_last_blink  = b;
  g_last_mouth  = m;
  g_last_cursor = c;
  g_last_scan   = s;
  g_content_dirty = false;
  return changed;
}

bool face_take_activate() {
  if (!g_activate) return false;
  g_activate = false;
  return true;
}

const char* face_expr_name() {
  switch (g_expr) {
    case FACE_THINK:  return "think";
    case FACE_TALK:   return "talk";
    case FACE_BUSY:   return "busy";
    case FACE_CODING: return "coding";
    case FACE_HAPPY:  return "happy";
    case FACE_ERROR:  return "error";
    case FACE_SLEEP:  return "sleep";
    case FACE_LOVE:   return "love";
    case FACE_WINK:   return "wink";
    case FACE_SAD:    return "sad";
    case FACE_WOW:    return "wow";
    case FACE_COOL:   return "cool";
    case FACE_SCAN:   return "scan";
    default:          return "idle";
  }
}
