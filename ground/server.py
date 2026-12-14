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
import gzip
import json
import os
import queue
import socket
import subprocess
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

import analyst
import ccsds
import otel
import record_reports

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

state = {"tick": None, "verdicts": [], "reports": {}, "target": None, "history": [], "last_rx": 0,
         "tc": [], "time_corr": []}
lock = threading.RLock()   # re-entrant: broadcast() may run while udp_loop holds it
clients = []          # SSE client queues
FAULTS = {"ai-spike", "inversion", "slow-server", "drift", "nav-search", "seu-hang", "seu-runaway", "none"}

# ---------- telecommands (CCSDS TC, ECSS PUS-C) ----------
# A fixed table: the dashboard names a command, the ground builds the packet. Commands wait
# on the ground until the satellite is in a pass (the uplink only exists then), are sent, and
# are tracked through the ST[1] verification reports that come back down.
EA_IDS = {"cpu_hog": 0x0101, "priority_inversion": 0x0102, "slow_server": 0x0103, "hung": 0x0107, "runaway": 0x0108}
TC_TABLE = {
    "ping": (17, 1, b"", "TC[17,1] are-you-alive"),
    "contain": (19, 8, b"", "TC[19,8] enable the event-action function (contain)"),
    "advise": (19, 9, b"", "TC[19,9] disable the event-action function (advise only)"),
    "ea-report": (19, 6, b"", "TC[19,6] report the event-action status"),
    "undo": (8, 1, b"\x01", "TC[8,1] perform function 1: undo all actions"),
    "time-8s": (9, 1, b"\x03", "TC[9,1] time report every 8 s"),
    "corrupt": (17, 1, b"", "TC[17,1] with one bit flipped in transit"),
}
for _c, _id in EA_IDS.items():
    TC_TABLE[f"enable:{_c}"] = (19, 4, bytes([1, _id >> 8, _id & 0xFF]), f"TC[19,4] enable event-action {_c}")
    TC_TABLE[f"disable:{_c}"] = (19, 5, bytes([1, _id >> 8, _id & 0xFF]), f"TC[19,5] disable event-action {_c}")
tc_seq = 0


def broadcast(obj):
    data = json.dumps(obj)
    with lock:
        for q in list(clients):
            try:
                q.put_nowait(data)
            except queue.Full:
                pass


def run_analyst(v, enabled):
    rec = REPLAY_REPORTS.get(str(v["incident"]))
    if rec:      # a real AI report saved with the recording (ground/record_reports.py)
        report = dict(rec, source=rec.get("source", "AI") + " (recorded)")
    else:
        report = analyst.analyze(v) if enabled else analyst.template(v)
    with lock:
        state["reports"][v["incident"]] = report
    with open(os.path.join(DATA, "reports.jsonl"), "a") as f:
        f.write(json.dumps({"incident": v["incident"], **report}) + "\n")
    broadcast({"type": "report", "incident": v["incident"], "report": report})


REPLAY = None          # path of the recording being replayed, when not live
REPLAY_REPORTS = {}    # incident -> AI report saved next to the recording, if any
OTEL = None            # otel.Exporter when --otlp is given
OTEL_T0 = time.time_ns()
recorder = None        # (gzip file, start time) while recording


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
        if recorder:
            f, t0 = recorder
            f.write(json.dumps([round(time.time() - t0, 3), msg], separators=(",", ":")) + "\n")
            if msg.get("type") != "tick" or int(msg.get("t", 0) * 10) % 20 == 0:
                f.flush()      # readable even if the server is stopped mid-recording
        handle(msg, addr[0], ai_enabled, vlog)


def replay_loop(path, ai_enabled):
    """Play a recording into the dashboard at its own pace, then start it again.
    Each loop restarts orbitraced's clock, which the dashboard already treats as a restart."""
    vlog = open(os.devnull, "w")
    while True:
        start = time.time()
        with gzip.open(path, "rt") as f:
            lines = iter(f)
            while True:
                try:
                    line = next(lines)
                    dt, msg = json.loads(line)
                except (StopIteration, EOFError, ValueError):
                    break                 # end of file, or the cut-off last line of a stopped recording
                wait = start + dt - time.time()
                if wait > 0:
                    time.sleep(wait)
                handle(msg, "replay", ai_enabled, vlog)
        time.sleep(2)


def handle(msg, source, ai_enabled, vlog):
    if True:
        with lock:
            state["target"] = source
            state["last_rx"] = time.time()
            if msg.get("type") == "tick":
                prev = state["tick"]
                if prev and msg["t"] < prev["t"]:
                    # orbitraced restarted: its incident numbers start again from 1
                    state["verdicts"], state["reports"], state["history"], state["recent"] = [], {}, [], []
                    state["escalations"], state["downlinked"] = [], []
                    broadcast({"type": "reset"})
                state["tick"] = msg
                if OTEL:
                    OTEL.tick(msg, OTEL_T0)
                state["recent"] = (state.get("recent", []) + [msg])[-200:]   # last 20 s
                for t in msg.get("tasks", []):
                    for r in t.get("fresh", []):
                        state["history"].append((msg["t"], t["name"], r))
                state["history"] = state["history"][-6000:]
            elif msg.get("type") == "verdict":
                if any(v["incident"] == msg["incident"] and v["detect_ns"] == msg["detect_ns"]
                       for v in state["verdicts"]):
                    return
                state["verdicts"].append(msg)
                state["verdicts"] = state["verdicts"][-200:]
                vlog.write(json.dumps(msg) + "\n")
                vlog.flush()
                threading.Thread(target=run_analyst, args=(msg, ai_enabled), daemon=True).start()
                if OTEL:
                    OTEL.finding(msg)
            elif msg.get("type") == "escalation":
                state["escalations"] = (state.get("escalations", []) + [msg])[-50:]
                if OTEL:
                    OTEL.escalation(msg)
            elif msg.get("type") == "downlink":
                # What really reached the ground over the pass-limited space link: a CCSDS
                # Space Packet with PUS-C telemetry. Only a packet that checks out is used.
                if "pkt" in msg:
                    try:
                        p = ccsds.decode(bytes.fromhex(msg["pkt"]))
                    except ValueError as e:
                        state.setdefault("bad_packets", []).append({"error": str(e), "pass": msg.get("pass")})
                        return
                    if not p["crc_ok"]:
                        state["crc_errors"] = state.get("crc_errors", 0) + 1
                        return
                    rec = p.pop("rec") or {}
                    tc_downlink(p, rec, msg.get("waited_s", 0))
                    msg = {"type": "downlink", "pass": msg["pass"], "waited_s": msg["waited_s"],
                           "bytes": p["octets"], "incident": rec.get("i", 0),
                           "sev": {(3, 25): -1, (5, 4): 0, (5, 3): 1}.get((p["service"], p["subtype"]), 2),
                           "packet": p, "rec": rec}
                state["downlinked"] = (state.get("downlinked", []) + [msg])[-200:]
        broadcast(msg)


def tc_view():
    return [{k: c[k] for k in ("seq", "name", "label", "status", "queued", "sent", "done", "code")} for c in state["tc"][-12:]]


def tc_downlink(p, rec, waited_s=0):
    """Match ST[1] reports to the commands sent; keep ST[19] and ST[9] results. Lock held."""
    svc, sub = p["service"], p["subtype"]
    if svc == 1:
        for c in state["tc"]:
            if c["seq"] == rec.get("req_seq"):
                c["status"] = {1: "accepted", 2: "rejected", 3: "executing", 7: "completed", 8: "failed"}.get(sub, c["status"])
                if "code" in rec:
                    c["code"] = f'{rec["code"]}: {rec["failure"]}'
                if sub in (2, 7, 8):
                    c["done"] = time.time()
        broadcast({"type": "tc", "tc": tc_view()})
    elif (svc, sub) == (19, 7):
        state["ea_report"] = {"ea": rec.get("ea", {}), "wall": time.time()}
    elif (svc, sub) == (17, 2):
        for c in reversed(state["tc"]):
            if c["name"] in ("ping",) and c["status"] in ("sent", "accepted"):
                c["status"] = "alive"
                break
    elif (svc, sub) == (9, 2) and "onboard_s" in rec and not REPLAY:   # replay timing is not reception time
        # Time correlation: on-board time against ground time at generation, i.e. reception
        # minus the time the report waited in the on-board queue (sent with the packet; the
        # lab link adds well under a millisecond). The slope of the fit is the clock drift.
        state["time_corr"] = (state["time_corr"] + [(rec["onboard_s"], time.time() - waited_s)])[-120:]


def time_corr_view():
    pts = state["time_corr"]
    if len(pts) < 2:
        return {"n": len(pts)}
    jit = 0.0
    xs, ys = [a for a, _ in pts], [b - a for a, b in pts]
    n, mx, my = len(xs), sum(xs) / len(xs), sum(ys) / len(ys)
    sxx = sum((x - mx) ** 2 for x in xs)
    slope = sum((x - mx) * (y - my) for x, y in zip(xs, ys)) / sxx if sxx else 0
    jit = max(abs(y - (my + slope * (x - mx))) for x, y in zip(xs, ys))
    # a drift estimate means something only over a long span; until then report the offset
    return {"n": n, "offset_s": ys[-1], "span_s": xs[-1] - xs[0], "resid_ms": jit * 1e3,
            "drift_ppm": slope * 1e6 if n >= 4 and xs[-1] - xs[0] >= 60 else None}


def tc_submit(name):
    global tc_seq
    if REPLAY:
        return "replaying a recording: there is no satellite to command"
    if name not in TC_TABLE:
        return None
    svc, sub, data, label = TC_TABLE[name]
    with lock:
        tc_seq = (tc_seq + 1) & 0x3FFF
        pkt = bytearray(ccsds.encode_tc(tc_seq, svc, sub, data, ack=0b1101))
        if name == "corrupt":
            pkt[9] ^= 0x04                       # a bit error the CRC must catch
        state["tc"].append({"seq": tc_seq, "name": name, "label": label, "hex": pkt.hex(),
                            "status": "waiting for pass", "queued": time.time(), "sent": None,
                            "done": None, "code": None})
        state["tc"] = state["tc"][-50:]
        broadcast({"type": "tc", "tc": tc_view()})
    return f"queued {label} (sequence {tc_seq})"


def uplink_loop():
    """Send waiting telecommands while the satellite is in a pass."""
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    while True:
        time.sleep(0.2)
        with lock:
            tick, target = state["tick"], state["target"]
            if not tick or not target or not tick.get("dl", {}).get("in_pass"):
                continue
            changed = False
            for c in state["tc"]:
                if c["status"] == "waiting for pass":
                    s.sendto(("tc " + c["hex"]).encode(), (target, 5556))
                    c["status"], c["sent"] = "sent", time.time()
                    changed = True
            if changed:
                broadcast({"type": "tc", "tc": tc_view()})


def send_cmd(cmd):
    if REPLAY:
        return "replaying a recording: there is no target to command"
    with lock:
        target = state["target"]
    if not target:
        return "no target heard from yet"
    s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    s.sendto(cmd.encode(), (target, 5556))
    return f"sent '{cmd}' to {target}"


def inject(fault, ms):
    if REPLAY:
        return "replaying a recording: faults cannot be injected (the recording already has them)"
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
                                   "link_errors": {"crc": state.get("crc_errors", 0),
                                                   "malformed": len(state.get("bad_packets", []))},
                                   "downlinked": state.get("downlinked", []),
                                   "tc": tc_view(), "ea_report": state.get("ea_report"),
                                   "time_corr": time_corr_view(),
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
        if self.path == "/api/tc":
            r = tc_submit(body.get("cmd", ""))
            if r is None:
                return self.send(400, '{"error":"unknown telecommand"}')
            return self.send(200, json.dumps({"result": r}))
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
    ap.add_argument("--record", metavar="FILE.jsonl.gz", help="save everything received from orbitraced")
    ap.add_argument("--otlp", metavar="URL",
                    help="also export to an OpenTelemetry collector, e.g. http://localhost:4318")
    ap.add_argument("--replay", metavar="FILE.jsonl.gz",
                    help="no target needed: play a recording into the dashboard, in a loop")
    a = ap.parse_args()
    global REPLAY, REPLAY_REPORTS, recorder, OTEL
    if a.otlp:
        OTEL = otel.Exporter(a.otlp)
        print(f"exporting OpenTelemetry (OTLP/HTTP JSON) to {a.otlp}", flush=True)
    if a.replay:
        REPLAY = a.replay
        side = record_reports.sidecar(a.replay)
        if os.path.exists(side):
            with open(side) as f:
                REPLAY_REPORTS = json.load(f)
            print(f"{len(REPLAY_REPORTS)} recorded AI reports from {side}", flush=True)
        threading.Thread(target=replay_loop, args=(a.replay, not a.no_ai), daemon=True).start()
        print(f"Orbitrace ground station, replaying {a.replay}: http://localhost:{a.port}", flush=True)
    else:
        if a.record:
            recorder = (gzip.open(a.record, "wt", compresslevel=6), time.time())
            print(f"recording to {a.record}", flush=True)
        threading.Thread(target=udp_loop, args=(a.udp, not a.no_ai), daemon=True).start()
        threading.Thread(target=uplink_loop, daemon=True).start()
        print(f"Orbitrace ground station: http://localhost:{a.port}  (UDP {a.udp})", flush=True)
    ThreadingHTTPServer(("0.0.0.0", a.port), Handler).serve_forever()


if __name__ == "__main__":
    main()
