#!/usr/bin/env python3
"""Stream LIVE bwoc agent activity to the BWOC Monitor robot face.

Polls the agent registry + sessions, detects real changes (session state,
inbox, status), and streams WHO / SAY to the device — the firmware auto-picks
the face expression from keywords in each line. When nothing changed it shows
a heartbeat for the most-active agent so the screen stays alive.

    bwoc-face.py --device 192.168.1.157            # over the LAN WebSocket (:81)
    bwoc-face.py --usb /dev/cu.usbmodem101         # over USB serial
    bwoc-face.py --device 192.168.1.157 --once     # one pass + exit

Stdlib only — reuses the WS client + USB link from bwoc-push.py.
"""
import argparse
import base64
import importlib.util
import json
import os
import socket
import struct
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
_spec = importlib.util.spec_from_file_location("push", os.path.join(HERE, "bwoc-push.py"))
push = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(push)


# --- transports -------------------------------------------------------------

class WsLink:
    """Persistent WebSocket text-frame sender to the device (ws://host:81)."""

    def __init__(self, host):
        h, _, p = host.partition(":")
        port = int(p) if p else 81
        self.s = socket.create_connection((h, port), timeout=5)
        self.s.settimeout(5)
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(
            (f"GET / HTTP/1.1\r\nHost: {h}:{port}\r\nUpgrade: websocket\r\n"
             f"Connection: Upgrade\r\nSec-WebSocket-Key: {key}\r\n"
             f"Sec-WebSocket-Version: 13\r\n\r\n").encode())
        resp = b""
        while b"\r\n\r\n" not in resp:
            resp += self.s.recv(1024)
        if b" 101 " not in resp.split(b"\r\n", 1)[0]:
            raise ConnectionError("WS handshake failed")

    def send(self, line):
        push._ws_send_text(self.s, line)
        try:
            self.s.recv(256)   # drain the device's ack
        except Exception:
            pass

    def close(self):
        try:
            self.s.close()
        except OSError:
            pass


class UsbAdapter:
    def __init__(self, port):
        self.link = push.UsbLink(port)
        self.link.wait_ready()

    def send(self, line):
        self.link.command(line, want=("<<OK", "<<ERR"))

    def close(self):
        self.link.close()


class MqttLink:
    """Minimal MQTT 3.1.1 publisher (stdlib only) — PUBLISH each line to the
    device's chat/face topic; the firmware (subscribed) routes it to the face.
    QoS 0, no extra deps."""

    def __init__(self, host, topic="bwoc/fleet/face", client_id="bwoc-face"):
        h, _, p = host.partition(":")
        port = int(p) if p else 1883
        self.topic = topic
        self.s = socket.create_connection((h, port), timeout=5)
        self.s.settimeout(5)
        cid = client_id.encode()
        vh = b"\x00\x04MQTT\x04\x02\x00\x3c"          # proto MQTT, lvl 4, clean, keepalive 60
        payload = struct.pack(">H", len(cid)) + cid
        self.s.sendall(b"\x10" + self._rl(len(vh) + len(payload)) + vh + payload)
        self.s.recv(4)                                # CONNACK

    @staticmethod
    def _rl(n):                                       # MQTT remaining-length varint
        out = b""
        while True:
            d = n % 128
            n //= 128
            out += bytes([d | (0x80 if n else 0)])
            if not n:
                return out

    def send(self, line):                             # PUBLISH QoS0 to the face topic
        t = self.topic.encode()
        body = struct.pack(">H", len(t)) + t + line.encode()
        self.s.sendall(b"\x30" + self._rl(len(body)) + body)

    def close(self):
        try:
            self.s.sendall(b"\xe0\x00")               # DISCONNECT
        except OSError:
            pass
        self.s.close()


# --- live activity ----------------------------------------------------------

def snapshot(ws):
    agents = json.loads(push.run_bwoc(ws, ["list", "--json"])).get("agents", [])
    sessions = json.loads(push.run_bwoc(ws, ["sessions", "--json"])).get("sessions", [])
    by_id = {}
    for s in sessions:
        aid = s.get("agentId")
        if aid:
            by_id[aid] = s.get("state", "")
    state = {}
    for a in agents:
        aid = a.get("id", "")
        state[aid] = {
            "status": a.get("status", ""),
            "inbox": int(a.get("inbox_count", 0) or 0),
            "session": by_id.get(aid),
        }
    return state


def line_for(st):
    """A human activity line whose keywords drive the face expression."""
    if st["status"] == "retired":
        return "retired — going to sleep"            # sleep
    if st["status"] == "stopped":
        return "stopped, idle for now"               # sleep
    sess = st["session"]
    if sess == "running":
        return "running a live session, building"    # busy
    if sess == "stale":
        return "session went stale, waiting"         # sleep
    if st["inbox"] > 50:
        return f"reviewing {st['inbox']} inbox messages"   # think
    if st["inbox"] > 0:
        return f"found {st['inbox']} new messages"   # wow
    return "active and ready, standing by"           # wink


# --- chat mode: stream real inbox message text ------------------------------

def ascii_trunc(s, n=46):
    """Device font is ASCII — drop non-ASCII, collapse whitespace, truncate."""
    s = (s or "").encode("ascii", "ignore").decode()
    s = " ".join(s.split())
    return s[:n]


def all_inbox(ws, agent_ids):
    """Every agent's inbox messages, flattened + sorted by timestamp."""
    out = []
    for a in agent_ids:
        try:
            d = json.loads(push.run_bwoc(ws, ["inbox", a, "--json"]))
            to = d.get("agent", a)
            for m in d.get("messages", []):
                out.append({"to": to, "from": m.get("from", "?"),
                            "msg": m.get("message", ""), "id": m.get("messageId", ""),
                            "ts": m.get("ts", "")})
        except Exception:  # noqa: BLE001 — a missing/empty inbox is fine
            pass
    out.sort(key=lambda m: m["ts"])
    return out


def chat_loop(link, ws, interval, once):
    """Tail every agent inbox; stream new messages as conversation lines.
    WHO = recipient agent, SAY = "<from>: <text>" — the face emotes from the
    message keywords."""
    agent_ids = [a.get("id") for a in
                 json.loads(push.run_bwoc(ws, ["list", "--json"])).get("agents", [])
                 if a.get("id")]

    def show(m):
        to = m["to"]
        frm = m["from"].replace("agent-", "")
        text = ascii_trunc(m["msg"])
        link.send(f"WHO {to}")
        link.send(f"SAY {frm}: {text}")
        print(f"[chat] {frm} -> {to.replace('agent-','')}: {text}")
        time.sleep(0.7)

    hist = all_inbox(ws, agent_ids)
    seen = {m["id"] for m in hist}
    for m in hist[-4:]:        # replay the last few so the screen isn't empty
        show(m)
    while not once:
        time.sleep(interval)
        try:
            for m in all_inbox(ws, agent_ids):
                if m["id"] in seen:
                    continue
                seen.add(m["id"])
                show(m)        # new message → stream it live
        except Exception as e:  # noqa: BLE001
            print(f"[chat] error: {e}", file=sys.stderr)


def main():
    ap = argparse.ArgumentParser(description="Stream live bwoc agent activity to the face")
    ap.add_argument("--device", help="device host[:81] for WebSocket streaming")
    ap.add_argument("--usb", metavar="PORT", help="device USB serial port")
    ap.add_argument("--mqtt", metavar="BROKER", help="MQTT broker host[:1883] — publish to the face topic")
    ap.add_argument("--topic", default="bwoc/fleet/face", help="MQTT face/chat topic")
    ap.add_argument("--workspace", default="~/workspaces/bwoc")
    ap.add_argument("--interval", type=float, default=4.0, help="poll seconds")
    ap.add_argument("--once", action="store_true")
    ap.add_argument("--chat", action="store_true",
                    help="stream real inbox MESSAGES (conversation text) instead of status")
    args = ap.parse_args()
    if not (args.device or args.usb or args.mqtt):
        ap.error("need a transport: --device (WS), --usb, or --mqtt")
    ws = os.path.expanduser(args.workspace)

    if args.mqtt:
        link = MqttLink(args.mqtt, args.topic)
        dest = f"mqtt://{args.mqtt} [{args.topic}]"
    elif args.usb:
        link = UsbAdapter(args.usb)
        dest = args.usb
    else:
        link = WsLink(args.device)
        dest = args.device
    print(f"[live] streaming → {dest}", file=sys.stderr)

    if args.chat:
        try:
            chat_loop(link, ws, args.interval, args.once)
        finally:
            link.close()
        return

    prev = {}
    rotate = 0
    try:
        while True:
            try:
                state = snapshot(ws)
                # Real events: agents whose session/inbox/status changed.
                changed = [aid for aid, s in state.items()
                           if prev.get(aid) != (s["status"], s["inbox"], s["session"])]
                # Priority: (1) real events interrupt immediately; (2) while any
                # agent is actively running, stick on it (cycle if several);
                # (3) otherwise idle-loop a roll-call through the whole fleet.
                active = [a for a, s in state.items() if s["session"] == "running"]
                if prev and changed:
                    feature = changed
                elif active:
                    feature = [active[rotate % len(active)]]
                    rotate += 1
                else:
                    pool = list(state)
                    feature = [pool[rotate % len(pool)]] if pool else []
                    rotate += 1

                for aid in feature:
                    st = state[aid]
                    link.send(f"WHO {aid}")
                    link.send(f"SAY {aid.replace('agent-','')}: {line_for(st)}")
                    print(f"[live] {aid:16} {line_for(st)}")
                    time.sleep(0.4)
                prev = {a: (s["status"], s["inbox"], s["session"]) for a, s in state.items()}
            except Exception as e:  # noqa: BLE001
                print(f"[live] error: {e}", file=sys.stderr)
            if args.once:
                break
            time.sleep(args.interval)
    finally:
        link.close()


if __name__ == "__main__":
    main()
