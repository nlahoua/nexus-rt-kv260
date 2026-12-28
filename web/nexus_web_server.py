#!/usr/bin/env python3
# SPDX-License-Identifier: PolyForm-Noncommercial-1.0.0
"""NEXUS-RT — Zero-dependency HTTP/REST Live Bridge for the Coupled 3D Digital Twin Cockpit.

Connects to `nexus_daemon` on TCP :9110 (auto-spawning local `build_host/nexus_daemon.exe`
if running standalone on Windows without an active daemon).
"""
from __future__ import annotations

import argparse
import http.server
import json
import mimetypes
import socket
import socketserver
import subprocess
import sys
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
STATIC_DIR = Path(__file__).resolve().parent / "static"


class DaemonBridge:
    def __init__(self, host: str, port: int) -> None:
        self.host = host
        self.port = port
        self._lock = threading.Lock()
        self._last_state: dict = {"connected": False, "is_silicon": False, "openamp_rebuilds": 0}

    def send_cmd(self, cmd: str, timeout: float = 4.0) -> dict:
        with self._lock:
            try:
                with socket.create_connection((self.host, self.port), timeout=timeout) as sock:
                    sock.settimeout(timeout)
                    sock.sendall((cmd.strip() + "\n").encode("utf-8"))
                    chunks: list[bytes] = []
                    while True:
                        data = sock.recv(65536)
                        if not data:
                            break
                        chunks.append(data)
                        if b"\n" in data:
                            break
                raw = b"".join(chunks).decode("utf-8", errors="replace").strip()
                if raw:
                    parsed = json.loads(raw)
                    parsed["connected"] = True
                    self._last_state = parsed
                    return parsed
            except Exception as exc:
                self._last_state["connected"] = False
                self._last_state["error"] = str(exc)
            return dict(self._last_state)


BRIDGE = DaemonBridge("127.0.0.1", 9110)


class Handler(http.server.SimpleHTTPRequestHandler):
    def __init__(self, *args, **kwargs):
        super().__init__(*args, directory=str(STATIC_DIR), **kwargs)

    def log_message(self, fmt: str, *args) -> None:
        pass

    def _send_json(self, obj: dict, status: int = 200) -> None:
        body = json.dumps(obj).encode("utf-8")
        self.send_response(status)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def end_headers(self) -> None:
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate, max-age=0")
        self.send_header("Pragma", "no-cache")
        super().end_headers()

    def do_GET(self) -> None:
        path = self.path.split("?", 1)[0]
        if path == "/api/state":
            self._send_json(BRIDGE.send_cmd("STATE?", timeout=2.0))
            return
        if path == "/api/health":
            self._send_json({"ok": True, "bridge_host": BRIDGE.host, "bridge_port": BRIDGE.port})
            return
        if path == "/":
            self.path = "/index.html"
        if "If-Modified-Since" in self.headers:
            del self.headers["If-Modified-Since"]
        super().do_GET()

    def do_POST(self) -> None:
        path = self.path.split("?", 1)[0]
        length = int(self.headers.get("Content-Length", "0") or "0")
        raw = self.rfile.read(length).decode("utf-8", errors="replace") if length > 0 else "{}"
        try:
            body = json.loads(raw) if raw.strip() else {}
        except Exception:
            body = {}

        if path == "/api/cmd":
            cmd = str(body.get("cmd", "")).strip()
            if not cmd:
                self._send_json({"error": "missing cmd"}, status=400)
                return
            self._send_json(BRIDGE.send_cmd(cmd, timeout=8.0))
            return
        if path == "/api/topo":
            st = int(body.get("state", 3))
            nodes = int(body.get("nodes", 16))
            hops = int(body.get("hops", 3))
            mask = body.get("mask", 0)
            fault = body.get("fault", 0)
            self._send_json(BRIDGE.send_cmd(f"TOPO state={st} nodes={nodes} hops={hops} mask={mask} fault={fault}"))
            return
        if path == "/api/sweep":
            self._send_json(BRIDGE.send_cmd("SWEEP", timeout=15.0))
            return
        if path == "/api/showcase":
            script = ROOT / "os" / "scripts" / "run_kv260_live_demo_measurements.py"
            if script.exists():
                subprocess.Popen(
                    [sys.executable, str(script), "--once", "--hold", "4", "--port", str(BRIDGE.port)],
                    stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                )
                self._send_json({"ok": True, "started": True})
            else:
                self._send_json({"ok": False, "error": "showcase script not found"}, status=404)
            return
        self._send_json({"error": "not found"}, status=404)


class ThreadedServer(socketserver.ThreadingMixIn, http.server.HTTPServer):
    allow_reuse_address = True
    daemon_threads = True


def maybe_spawn_daemon(daemon_port: int) -> subprocess.Popen | None:
    try:
        with socket.create_connection(("127.0.0.1", daemon_port), timeout=0.3):
            return None
    except OSError:
        pass
    for cand in (ROOT / "build_host" / "nexus_daemon.exe", ROOT / "build_kv260" / "nexus_daemon"):
        if cand.exists():
            proc = subprocess.Popen([str(cand), "--port", str(daemon_port)], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            for _ in range(25):
                try:
                    with socket.create_connection(("127.0.0.1", daemon_port), timeout=0.2):
                        return proc
                except OSError:
                    time.sleep(0.1)
            return proc
    return None


def main() -> int:
    global BRIDGE
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8095)
    ap.add_argument("--daemon-host", default="127.0.0.1")
    ap.add_argument("--daemon-port", type=int, default=9110)
    ap.add_argument("--no-spawn", action="store_true")
    args = ap.parse_args()

    mimetypes.add_type("application/javascript", ".js")
    BRIDGE = DaemonBridge(args.daemon_host, args.daemon_port)
    child = None if args.no_spawn else maybe_spawn_daemon(args.daemon_port)
    try:
        with ThreadedServer(("0.0.0.0", args.port), Handler) as srv:
            print(f"[nexus_web_server] http://127.0.0.1:{args.port} -> daemon {args.daemon_host}:{args.daemon_port}", flush=True)
            srv.serve_forever()
    finally:
        if child is not None:
            child.terminate()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
