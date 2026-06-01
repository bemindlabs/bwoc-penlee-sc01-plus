#!/usr/bin/env python3
"""Push a BWOC fleet snapshot to a BWOC Monitor device over WebSocket or USB.

Runs the `bwoc` CLI, composes a compact JSON payload, and sends it to the
device on a loop. The device is a passive display; this script (on a host
that can run `bwoc`) is the data source. Two transports:

  • WebSocket (default) — one text frame per push to ws://<device>:81.
  • USB serial (--usb)  — a `FLEET <json>` line to the device's USB console
                          (115200). Works with no network at all, and can
                          also configure Wi-Fi over the cable (--set-wifi).

Wi-Fi provisioning otherwise lives on the HTTP server (port 80) / BLE; fleet
*data* ingests over WebSocket :81, BLE, or USB. Matches the firmware in
src/ws_server.cpp and src/usb.cpp.

Usage:
    bwoc-push.py --device 192.168.1.42 [--workspace ~/workspaces/bwoc]
                 [--interval 5] [--once]
    bwoc-push.py --usb /dev/cu.usbmodem101 [--set-wifi SSID:PASS] [--once]

No third-party dependencies — stdlib only (a minimal RFC 6455 WebSocket
client and a termios serial link are implemented below).
"""
import argparse
import base64
import json
import os
import socket
import struct
import subprocess
import sys
import time


def run_bwoc(workspace, args):
    cmd = ["bwoc", *args, "--workspace", workspace]
    out = subprocess.run(cmd, capture_output=True, text=True)
    if out.returncode != 0:
        raise RuntimeError(f"{' '.join(cmd)} -> {out.returncode}: {out.stderr.strip()}")
    return out.stdout


def parse_fleet_health(text):
    """Parse `bwoc fleet health` text into (signals, summary).

    Each signal opens with a "[ok ]/[warn]/[info]" marker line; the report
    ends with a "N ok · N warn · N info" summary line.
    """
    signals, summary = [], ""
    for raw in text.splitlines():
        line = raw.strip()
        if not line or line.startswith("===") or line.startswith("BWOC Fleet"):
            continue
        if " ok ·" in line or " ok·" in line:
            summary = line.split("(")[0].strip()
            continue
        level = None
        for key in ("ok", "warn", "info"):
            if f"[{key}" in line:
                level = key
                break
        if level:
            after = line.split("]", 1)[1].strip() if "]" in line else line
            title = after.split(". ", 1)[1] if ". " in after else after
            # The device font is ASCII-only; drop the Pali parenthetical
            # ("Regular meetings (abhiṇha-sannipāta)" -> "Regular meetings")
            # and any stray non-ASCII so titles render cleanly on the LCD.
            title = title.split(" (", 1)[0].strip()
            title = title.encode("ascii", "ignore").decode()
            signals.append({"level": level, "title": title})
    return signals, summary


def build_payload(workspace):
    agents_raw = json.loads(run_bwoc(workspace, ["list", "--json"])).get("agents", [])
    sessions_raw = json.loads(run_bwoc(workspace, ["sessions", "--json"])).get("sessions", [])
    signals, summary = parse_fleet_health(run_bwoc(workspace, ["fleet", "health"]))

    agents = [
        {
            "id": a.get("id", ""),
            "status": a.get("status", ""),
            "running": bool(a.get("running", False)),
            "inbox": int(a.get("inbox_count", 0) or 0),
        }
        for a in agents_raw
    ]
    counts = {
        "agents": len(agents),
        "active": sum(1 for a in agents if a["status"] == "active"),
        "running": sum(1 for a in agents if a["running"]),
        "sessions": len(sessions_raw),
        "inbox": sum(a["inbox"] for a in agents),
    }
    return {"summary": summary, "counts": counts, "signals": signals, "agents": agents}


DEFAULT_WS_PORT = 81  # matches WS_PORT in include/config.h


def _ws_send_text(sock, text):
    """Send one masked client text frame (FIN=1, opcode=0x1), per RFC 6455."""
    data = text.encode()
    header = bytearray([0x81])  # FIN + text opcode
    n = len(data)
    if n < 126:
        header.append(0x80 | n)
    elif n < (1 << 16):
        header.append(0x80 | 126)
        header += struct.pack(">H", n)
    else:
        header.append(0x80 | 127)
        header += struct.pack(">Q", n)
    # Clients MUST mask. A fixed mask is spec-legal; randomness is only
    # needed against broken proxies, which a direct LAN socket has none of.
    mask = b"\x37\xfa\x21\x3d"
    header += mask
    masked = bytes(b ^ mask[i & 3] for i, b in enumerate(data))
    sock.sendall(bytes(header) + masked)


def _ws_recv_text(sock):
    """Read one (server, unmasked) text/close frame; return its payload str."""
    def recv_exactly(n):
        buf = b""
        while len(buf) < n:
            chunk = sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("socket closed mid-frame")
            buf += chunk
        return buf

    b0, b1 = recv_exactly(2)
    length = b1 & 0x7F
    if length == 126:
        length = struct.unpack(">H", recv_exactly(2))[0]
    elif length == 127:
        length = struct.unpack(">Q", recv_exactly(8))[0]
    if b1 & 0x80:  # server frames are normally unmasked; handle it anyway
        mask = recv_exactly(4)
        data = recv_exactly(length)
        data = bytes(c ^ mask[i & 3] for i, c in enumerate(data))
    else:
        data = recv_exactly(length)
    return data.decode("utf-8", "replace")


def push(device, payload):
    """Open a WebSocket to the device, send the snapshot, return the ACK."""
    host, _, port_s = device.partition(":")
    port = int(port_s) if port_s else DEFAULT_WS_PORT

    sock = socket.create_connection((host, port), timeout=5)
    try:
        sock.settimeout(5)
        key = base64.b64encode(os.urandom(16)).decode()
        handshake = (
            f"GET / HTTP/1.1\r\n"
            f"Host: {host}:{port}\r\n"
            f"Upgrade: websocket\r\n"
            f"Connection: Upgrade\r\n"
            f"Sec-WebSocket-Key: {key}\r\n"
            f"Sec-WebSocket-Version: 13\r\n\r\n"
        )
        sock.sendall(handshake.encode())

        # Read the HTTP upgrade response (ends at the blank line).
        resp = b""
        while b"\r\n\r\n" not in resp:
            chunk = sock.recv(1024)
            if not chunk:
                raise ConnectionError("no handshake response")
            resp += chunk
        if b" 101 " not in resp.split(b"\r\n", 1)[0]:
            raise ConnectionError(f"handshake failed: {resp.split(chr(13).encode())[0]!r}")

        _ws_send_text(sock, json.dumps(payload))
        return _ws_recv_text(sock)  # device replies {"ok":true} or {"error":...}
    finally:
        sock.close()


# --- USB serial transport (stdlib termios; no pyserial) --------------------

class UsbLink:
    """Minimal line-oriented link to the device USB console (115200, 8N1).

    Opening the port resets the ESP32-S3 (USB-CDC auto-reset), so we open
    once, wait for the "<<READY" banner, then stream FLEET lines — never
    reopen per push, which would reboot the device every interval.
    """

    def __init__(self, port, baud=115200):
        import termios
        self.fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        attrs = termios.tcgetattr(self.fd)
        speed = getattr(termios, f"B{baud}", termios.B115200)
        # raw 8N1, no flow control, ignore modem lines (CLOCAL).
        attrs[0] = 0  # iflag
        attrs[1] = 0  # oflag
        attrs[2] = termios.CREAD | termios.CLOCAL | termios.CS8  # cflag
        attrs[3] = 0  # lflag
        attrs[4] = speed
        attrs[5] = speed
        termios.tcsetattr(self.fd, termios.TCSANOW, attrs)
        self._buf = b""

    def _write_all(self, data):
        # A non-blocking tty fd accepts only part of a large write per call;
        # loop until the whole line (often >1 KB of JSON) is out, or the
        # device sees a truncated, newline-less line -> bad JSON.
        import select
        view = memoryview(data)
        while view:
            try:
                n = os.write(self.fd, view)
                view = view[n:]
            except BlockingIOError:
                select.select([], [self.fd], [], 1.0)

    def _lines(self, timeout):
        import select
        end = time.time() + timeout
        while True:
            remaining = end - time.time()
            if remaining <= 0:
                return
            r, _, _ = select.select([self.fd], [], [], remaining)
            if not r:
                continue
            try:
                chunk = os.read(self.fd, 4096)
            except BlockingIOError:
                continue
            if not chunk:
                continue
            self._buf += chunk
            while b"\n" in self._buf:
                raw, self._buf = self._buf.split(b"\n", 1)
                yield raw.decode("utf-8", "replace").strip("\r")

    def _drain(self):
        # Discard any buffered/late replies so a command reads only its own.
        self._buf = b""
        for _ in self._lines(0.05):
            pass

    def wait_ready(self, timeout=6):
        for line in self._lines(timeout):
            if line.startswith("<<READY"):
                return True
        return False

    def command(self, line, want=("<<OK", "<<ERR", "<<WIFI", "<<INFO", "<<PONG"),
                timeout=4):
        self._drain()
        self._write_all((line + "\n").encode())
        for resp in self._lines(timeout):
            if resp.startswith(want):
                return resp
        return None

    def set_wifi(self, ssid, password):
        self.command(f"WIFI SSID {ssid}")
        self.command(f"WIFI PASS {password}")
        return self.command("WIFI APPLY 1")

    def close(self):
        try:
            os.close(self.fd)
        except OSError:
            pass


def run_usb(args, workspace):
    link = UsbLink(args.usb)
    print(f"[usb] opened {args.usb} (device resets on connect)…", file=sys.stderr)
    link.wait_ready()  # device reboots on open; wait for the console banner

    if args.set_wifi:
        ssid, _, password = args.set_wifi.partition(":")
        ack = link.set_wifi(ssid.strip(), password)
        print(f"[usb] set-wifi {ssid!r} -> {ack}")

    while True:
        try:
            payload = build_payload(workspace)
            body = json.dumps(payload, separators=(",", ":"))
            ack = link.command("FLEET " + body)
            print(f"[usb] {ack} — {payload['counts']} | {payload['summary']}")
        except Exception as e:  # noqa: BLE001 — operator loop, keep going
            print(f"[usb] error: {e}", file=sys.stderr)
        if args.once:
            break
        time.sleep(args.interval)
    link.close()


def main():
    ap = argparse.ArgumentParser(description="Push BWOC fleet status to a device")
    ap.add_argument("--device", help="device IP or host[:port] (WebSocket, default port 81)")
    ap.add_argument("--usb", metavar="PORT",
                    help="push over the USB serial console instead, e.g. /dev/cu.usbmodem101")
    ap.add_argument("--set-wifi", metavar="SSID:PASS",
                    help="(USB only) provision Wi-Fi over the cable before pushing")
    ap.add_argument("--workspace", default="~/workspaces/bwoc",
                    help="BWOC workspace root passed to `bwoc --workspace`")
    ap.add_argument("--interval", type=float, default=5.0, help="seconds between pushes")
    ap.add_argument("--once", action="store_true", help="push a single snapshot and exit")
    args = ap.parse_args()

    if not args.device and not args.usb:
        ap.error("one of --device (WebSocket) or --usb (serial) is required")

    workspace = os.path.expanduser(args.workspace)

    if args.usb:
        run_usb(args, workspace)
        return

    while True:
        try:
            payload = build_payload(workspace)
            ack = push(args.device, payload)
            print(f"[push] {ack} — {payload['counts']} | {payload['summary']}")
        except Exception as e:  # noqa: BLE001 — operator-facing loop, keep going
            print(f"[push] error: {e}", file=sys.stderr)
        if args.once:
            break
        time.sleep(args.interval)


if __name__ == "__main__":
    main()
