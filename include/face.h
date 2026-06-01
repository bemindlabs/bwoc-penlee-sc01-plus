// Screen-server mode — a robot face that reacts to agent activity, with a
// streaming text log beneath it.
//
// The device becomes a live "agent presence": the host streams expression
// changes and activity lines, and the panel renders an animated face (eyes
// blink/look, mouth talks) plus a scrolling text area. Fed over the USB
// console or a WebSocket text frame:
//
//   FACE <idle|think|talk|busy|happy|error>   -> set expression
//   SAY  <text…>                              -> append an activity line
//
// Receiving either switches the panel into face mode ("screen server").
#pragma once

#include <cstdint>
#include "lgfx_sc01_plus.hpp"

enum FaceExpr : uint8_t {
  FACE_IDLE = 0,
  FACE_THINK,
  FACE_TALK,
  FACE_BUSY,
  FACE_CODING,
  FACE_HAPPY,
  FACE_ERROR,
  FACE_SLEEP,   // resting / offline — closed eyes + zZz
  FACE_LOVE,    // delighted — heart eyes
  FACE_WINK,    // playful ack — one eye winks
  FACE_SAD,     // gentle disappointment
  FACE_WOW,     // surprised — wide eyes, open mouth
  FACE_COOL,    // confident / done — sunglasses
  FACE_SCAN,    // searching — eyes sweep side to side
};

void face_init();

// Set the expression from a word (idle/think/talk/busy/happy/error).
// Returns false if unrecognized. Marks the panel for face mode.
bool face_set_expr(const char* word);

// Set the agent name shown on the face nameplate. Marks face mode.
void face_set_agent(const char* name);

// Append a line to the streaming activity log (also nudges to "talk").
void face_say(const char* text);

// Render the full-screen robot face + text stream into the sprite.
void face_render(lgfx::LGFX_Sprite& g, uint32_t now_ms);

// True when an animation frame (blink / mouth) or new content needs a
// repaint — call from the loop while the face page is showing.
bool face_take_dirty();

// True once after a FACE/SAY arrived, so the loop can switch to the face
// page (screen-server activation).
bool face_take_activate();

const char* face_expr_name();
