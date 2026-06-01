// LAN WebSocket fleet-ingest server. See include/ws_server.h.

#include <Arduino.h>
#include <WebSocketsServer.h>
#include <strings.h>  // strncasecmp

#include "config.h"
#include "face.h"
#include "fleet.h"
#include "ws_server.h"

namespace {

WebSocketsServer ws(WS_PORT);
volatile bool    g_dirty = false;

void on_event(uint8_t num, WStype_t type, uint8_t* payload, size_t len) {
  switch (type) {
    case WStype_CONNECTED:
      Serial.printf("[ws] client %u connected\n", num);
      break;
    case WStype_DISCONNECTED:
      Serial.printf("[ws] client %u disconnected\n", num);
      break;
    case WStype_TEXT: {
      // arduinoWebSockets NUL-terminates TEXT payloads, so it is safe to
      // treat the buffer as a C string.
      const char* msg = reinterpret_cast<const char*>(payload);
      // Screen-server control frames: "FACE <expr>" / "SAY <text>".
      if (!strncasecmp(msg, "FACE ", 5)) {
        ws.sendTXT(num, face_set_expr(msg + 5) ? "{\"ok\":true}"
                                               : "{\"error\":\"expr\"}");
      } else if (!strncasecmp(msg, "SAY ", 4)) {
        face_say(msg + 4);
        ws.sendTXT(num, "{\"ok\":true}");
      } else if (!strncasecmp(msg, "WHO ", 4)) {
        face_set_agent(msg + 4);
        ws.sendTXT(num, "{\"ok\":true}");
      } else if (fleet_ingest(msg, millis())) {
        g_dirty = true;
        ws.sendTXT(num, "{\"ok\":true}");
      } else {
        ws.sendTXT(num, "{\"error\":\"bad json\"}");
      }
      break;
    }
    default:
      break;
  }
}

}  // namespace

void ws_init() {
  ws.begin();
  ws.onEvent(on_event);
  Serial.printf("[ws] fleet server on :%d\n", WS_PORT);
}

void ws_tick() {
  ws.loop();
}

bool ws_take_fleet_dirty() {
  if (!g_dirty) return false;
  g_dirty = false;
  return true;
}

int ws_client_count() {
  return ws.connectedClients();
}
