#!/usr/bin/env python3
"""
Orbitrace ground station (F6). Python standard library only.

  - receives orbitraced's UDP telemetry on :5555 (10 Hz ticks + one packet per verdict)
  - serves the live dashboard on http://localhost:8080 (Server-Sent Events)
  - sends commands back to the target on UDP :5556 (advise on/off, undo)
  - demo fault injector: runs fsw_inject on the target over ssh
  - AI incident analyst for each verdict (analyst.py; optional Anthropic SDK)

Usage: python3 ground/server.py [--port 8080] [--udp 5555] [--no-ai]
"""
import argparse
import json
import os
import queue
import socket
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import analyst

HERE = os.path.dirname(os.path.abspath(__file__))
# TeX Gyre Heros (GUST Font License), served locally: the page loads nothing from the network
FONTS = {"/fonts/heros-regular.otf": "texgyreheros-regular.otf"}
# three.js r170 (MIT, static/vendor/THREE-LICENSE.txt), served locally for Figure 3
JS = "text/javascript; charset=utf-8"
VENDOR = {   # fixed table: request path -> (file under static/, content type); nothing else is served
    "/vendor/three.module.min.js": ("vendor/three.module.min.js", JS),
    "/vendor/jsm/loaders/GLTFLoader.js": ("vendor/jsm/loaders/GLTFLoader.js", JS),
    "/vendor/jsm/utils/BufferGeometryUtils.js": ("vendor/jsm/utils/BufferGeometryUtils.js", JS),
    "/vendor/satellite.min.js": ("vendor/satellite.min.js", JS),
    "/vendor/jsm/loaders/DRACOLoader.js": ("vendor/jsm/loaders/DRACOLoader.js", JS),
    "/vendor/jsm/libs/draco/gltf/draco_wasm_wrapper.js": ("vendor/jsm/libs/draco/gltf/draco_wasm_wrapper.js", JS),
    "/vendor/jsm/libs/draco/gltf/draco_decoder.wasm": ("vendor/jsm/libs/draco/gltf/draco_decoder.wasm", "application/wasm"),
    "/space/earth-day.jpg": ("space/earth-day.jpg", "image/jpeg"),
    "/space/earth-night.jpg": ("space/earth-night.jpg", "image/jpeg"),
    "/space/landsat8.glb": ("space/landsat8.glb", "model/gltf-binary"),
    "/space/landsat8.tle": ("space/landsat8.tle", "text/plain; charset=utf-8"),
}
DATA = os.path.join(HERE, "data")
os.makedirs(DATA, exist_ok=True)

state = {"tick": None, "verdicts": [], "reports": {}, "target": None, "history": [], "last_rx": 0}
lock = threading.RLock()   # re-entrant: broadcast() may run while udp_loop holds it
clients = []          # SSE client queues
FAULTS = {"ai-spike", "inversion", "slow-server", "drift", "nav-search", "none"}


def broadcast(obj):
    data = json.dumps(obj)
    with lock:
        for q in list(clients):
            try:
                q.put_nowait(data)
            except queue.Full:
                pass


def run_analyst(v, enabled):
    report = analyst.analyze(v) if enabled else analyst.template(v)
    with lock:
        state["reports"][v["incident"]] = report
    with open(os.path.join(DATA, "reports.jsonl"), "a") as f:
        f.write(json.dumps({"incident": v["incident"], **report}) + "\n")
    broadcast({"type": "report", "incident": v["incident"], "report": report})


def udp_loop(port, ai_enabled):
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("0.0.0.0", port))
    vlog = open(os.path.join(DATA, "verdicts.jsonl"), "a")
    while True:
        data, addr = sock.recvfrom(65535)
        try:
            msg = json.loads(data.decode())
        except ValueError:
            continue
        with lock:
            state["target"] = addr[0]
            state["last_rx"] = time.time()
            if msg.get("type") == "tick":
                prev = state["tick"]
                if prev and msg["t"] < prev["t"]:
                    # orbitraced restarted: its incident numbers start again from 1
                    state["verdicts"], state["reports"], state["history"], state["recent"] = [], {}, [], []
                    state["escalations"], state["downlinked"] = [], []
                    broadcast({"type": "reset"})
                state["tick"] = msg
                state["recent"] = (state.get("recent", []) + [msg])[-200:]   # last 20 s
                for t in msg.get("tasks", []):
                    for r in t.get("fresh", []):
                        state["history"].append((msg["t"], t["name"], r))
                state["history"] = state["history"][-6000:]
            elif msg.get("type") == "verdict":
                if any(v["incident"] == msg["incident"] and v["detect_ns"] == msg["detect_ns"]
                       for v in state["verdicts"]):
                    continue
                state["verdicts"].append(msg)
                state["verdicts"] = state["verdicts"][-200:]
                vlog.write(json.dumps(msg) + "\n")
                vlog.flush()
                threading.Thread(target=run_analyst, args=(msg, ai_enabled), daemon=True).start()
            elif msg.get("type") == "escalation":
                state["escalations"] = (state.get("escalations", []) + [msg])[-50:]
            elif msg.get("type") == "downlink":
                # what really reached the ground over the pass-limited space link
                state["downlinked"] = (state.get("downlinked", []) + [msg])[-200:]
        broadcast(msg)


def send_cmd(cmd):
    with lock:
        target = state["target"]
    if not target:
        return "no target heard from yet"
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.sendto(cmd.encode(), (target, 5556))
    return f"sent '{cmd}' to {target}"


def inject(fault, ms):
    with lock:
        target = state["target"]
    if not target:
        return "no target heard from yet"
    r = subprocess.run(
        ["ssh", "-o", "StrictHostKeyChecking=no", "-o", "UserKnownHostsFile=/dev/null",
         "-o", "LogLevel=ERROR", "-o", "ConnectTimeout=5", f"root@{target}",
         f"/data/orbitrace/bin/fsw_inject {fault} {int(ms)}"],
        capture_output=True, text=True, timeout=15)
    out = (r.stdout + r.stderr).strip()
    broadcast({"type": "inject", "fault": fault, "out": out, "wall": time.time()})
    return out


class Handler(BaseHTTPRequestHandler):
    def log_message(self, *a):
        pass

    def send(self, code, body, ctype="application/json"):
        b = body.encode() if isinstance(body, str) else body
        self.send_response(code)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(b)))
        self.send_header("Cache-Control", "no-store")
        self.end_headers()
        self.wfile.write(b)

    def do_GET(self):
        self.path = self.path.split("?", 1)[0]          # routes ignore the query string
        if self.path in ("/", "/index.html"):
            with open(os.path.join(HERE, "static", "index.html"), "rb") as f:
                return self.send(200, f.read(), "text/html; charset=utf-8")
        if self.path in VENDOR:                         # fixed list, like the fonts
            name, ctype = VENDOR[self.path]
            with open(os.path.join(HERE, "static", name), "rb") as f:
                return self.send(200, f.read(), ctype)
        if self.path in FONTS:                          # fixed list: no path is built from the request
            with open(os.path.join(HERE, "static", "fonts", FONTS[self.path]), "rb") as f:
                return self.send(200, f.read(), "font/otf")
        if self.path == "/api/state":
            with lock:
                body = json.dumps({"tick": state["tick"], "verdicts": state["verdicts"],
                                   "reports": state["reports"], "target": state["target"],
                                   "history": state["history"][-3000:],
                                   "recent": state.get("recent", []),
                                   "escalations": state.get("escalations", []),
                                   "downlinked": state.get("downlinked", []),
                                   "link_age": time.time() - state["last_rx"] if state["last_rx"] else None})
            return self.send(200, body)
        if self.path == "/events":
            q = queue.Queue(maxsize=500)
            with lock:
                clients.append(q)
            self.send_response(200)
            self.send_header("Content-Type", "text/event-stream")
            self.send_header("Cache-Control", "no-store")
            self.end_headers()
            try:
                while True:
                    try:
                        data = q.get(timeout=10)
                        self.wfile.write(f"data: {data}\n\n".encode())
                    except queue.Empty:
                        self.wfile.write(b": keepalive\n\n")
                    self.wfile.flush()
            except (BrokenPipeError, ConnectionResetError):
                pass
            finally:
                with lock:
                    clients.remove(q)
            return
        self.send(404, '{"error":"not found"}')

    def do_POST(self):
        n = int(self.headers.get("Content-Length", 0))
        try:
            body = json.loads(self.rfile.read(n) or b"{}")
        except ValueError:
            return self.send(400, '{"error":"bad json"}')
        if self.path == "/api/cmd":
            cmd = body.get("cmd", "")
            if cmd not in ("advise on", "advise off", "undo"):
                return self.send(400, '{"error":"unknown command"}')
            return self.send(200, json.dumps({"result": send_cmd(cmd)}))
        if self.path == "/api/inject":
            fault = body.get("fault", "")
            if fault not in FAULTS:
                return self.send(400, '{"error":"unknown fault"}')
            return self.send(200, json.dumps({"result": inject(fault, body.get("ms", 3000))}))
        self.send(404, '{"error":"not found"}')


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port", type=int, default=8080)
    ap.add_argument("--udp", type=int, default=5555)
    ap.add_argument("--no-ai", action="store_true", help="use the template report, never call Claude")
    a = ap.parse_args()
    threading.Thread(target=udp_loop, args=(a.udp, not a.no_ai), daemon=True).start()
    print(f"Orbitrace ground station: http://localhost:{a.port}  (UDP {a.udp})", flush=True)
    ThreadingHTTPServer(("0.0.0.0", a.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
