"""
otel.py - export Orbitrace to any OpenTelemetry backend (Grafana, Jaeger, Honeycomb,
Datadog, an OpenTelemetry Collector...) over OTLP/HTTP with JSON encoding.

  findings     -> traces: one span per finding, the wait chain as span events
  escalations  -> logs, severity ERROR
  rate groups  -> metrics every 10 s: deadline misses (cumulative sum), p95 response and
                  the 1-in-10^9 response estimate (gauges), monitor CPU (gauge)

Standard library only. Sending happens on a background thread with a bounded queue: a slow
or absent collector never blocks the ground station (failures are counted, data is dropped).
"""
import json
import os
import queue
import threading
import time
import urllib.request

SERVICE = [{"key": "service.name", "value": {"stringValue": "orbitrace"}},
           {"key": "service.namespace", "value": {"stringValue": "ground-station"}},
           {"key": "telemetry.sdk.language", "value": {"stringValue": "python"}}]
SCOPE = {"name": "orbitrace.ground", "version": "1.0.0"}


def attr(k, v):
    if isinstance(v, bool):
        return {"key": k, "value": {"boolValue": v}}
    if isinstance(v, int):
        return {"key": k, "value": {"intValue": str(v)}}
    if isinstance(v, float):
        return {"key": k, "value": {"doubleValue": v}}
    return {"key": k, "value": {"stringValue": str(v)}}


class Exporter:
    def __init__(self, endpoint):
        self.endpoint = endpoint.rstrip("/")
        self.q = queue.Queue(maxsize=500)
        self.sent = self.failed = self.dropped = 0
        self.last_metrics = 0
        threading.Thread(target=self._run, daemon=True).start()

    # ---------------------------------------------------------------- building
    def finding(self, v, report=None):
        end = time.time_ns()
        start = end - int(v.get("blame_ms", 0) * 1e6)
        attrs = [attr("orbitrace.incident", int(v["incident"])), attr("orbitrace.cause", v["cause"]),
                 attr("orbitrace.late_task", v["late_task"]), attr("orbitrace.late_ms", float(v["late_ms"])),
                 attr("orbitrace.deadline_ms", float(v["deadline_ms"])), attr("orbitrace.action", v.get("action", "")),
                 attr("orbitrace.trigger", v.get("reason", "")), attr("orbitrace.mission_mode", v.get("sat_mode", "")),
                 attr("orbitrace.samples_agree", int(v.get("agree", 0))), attr("orbitrace.samples", int(v.get("samples", 0))),
                 attr("orbitrace.blackbox", v.get("blackbox", ""))]
        if v.get("culprit"):
            attrs.append(attr("orbitrace.culprit", v["culprit"]))
        if v.get("lock"):
            attrs.append(attr("orbitrace.lock", v["lock"]))
        events = [{"timeUnixNano": str(start + i * 1000), "name": "wait chain step",
                   "attributes": [attr("step", i + 1), attr("text", c)]} for i, c in enumerate(v.get("chain", []))]
        missed = v["late_ms"] > v["deadline_ms"]
        span = {"traceId": os.urandom(16).hex(), "spanId": os.urandom(8).hex(),
                "name": f'finding {v["cause"]}', "kind": 1,
                "startTimeUnixNano": str(start), "endTimeUnixNano": str(end),
                "attributes": attrs, "events": events,
                "status": {"code": 2 if missed else 1,
                           "message": f'{v["late_task"]} late {v["late_ms"]:.1f} ms' if missed else ""}}
        self._put("/v1/traces", {"resourceSpans": [{"resource": {"attributes": SERVICE},
                                                    "scopeSpans": [{"scope": SCOPE, "spans": [span]}]}]})

    def escalation(self, e):
        rec = {"timeUnixNano": str(time.time_ns()), "observedTimeUnixNano": str(time.time_ns()),
               "severityNumber": 17, "severityText": "ERROR", "body": {"stringValue": e.get("why", "")},
               "attributes": [attr("orbitrace.event", "escalation"), attr("orbitrace.incident", int(e.get("incident", 0))),
                              attr("orbitrace.safe_mode_requested", bool(e.get("requested")))]}
        self._put("/v1/logs", {"resourceLogs": [{"resource": {"attributes": SERVICE},
                                                 "scopeLogs": [{"scope": SCOPE, "logRecords": [rec]}]}]})

    def tick(self, t, start_unix_ns):
        now = time.time()
        if now - self.last_metrics < 10:
            return
        self.last_metrics = now
        ts = str(time.time_ns())
        misses, p95, pw = [], [], []
        for task in t.get("tasks", []):
            a = [attr("task", task["name"]), attr("critical", bool(task.get("critical")))]
            misses.append({"asInt": str(task.get("misses", 0)), "timeUnixNano": ts,
                           "startTimeUnixNano": str(start_unix_ns), "attributes": a})
            p95.append({"asDouble": float(task.get("p95", 0)), "timeUnixNano": ts, "attributes": a})
            if task.get("pwcet_ms", -1) >= 0:
                pw.append({"asDouble": float(task["pwcet_ms"]), "timeUnixNano": ts, "attributes": a})
        metrics = [
            {"name": "orbitrace.deadline_misses", "unit": "{job}", "description": "Jobs that missed their deadline",
             "sum": {"aggregationTemporality": 2, "isMonotonic": True, "dataPoints": misses}},
            {"name": "orbitrace.response_time.p95", "unit": "ms", "gauge": {"dataPoints": p95}},
            {"name": "orbitrace.monitor_cpu", "unit": "%", "gauge": {"dataPoints": [
                {"asDouble": float(t.get("daemon_cpu", 0)), "timeUnixNano": ts}]}},
        ]
        if pw:
            metrics.append({"name": "orbitrace.response_time.pwcet_1e9", "unit": "ms",
                            "description": "Response time exceeded once in 10^9 jobs (Gumbel fit of block maxima)",
                            "gauge": {"dataPoints": pw}})
        self._put("/v1/metrics", {"resourceMetrics": [{"resource": {"attributes": SERVICE},
                                                       "scopeMetrics": [{"scope": SCOPE, "metrics": metrics}]}]})

    # ---------------------------------------------------------------- sending
    def _put(self, path, body):
        try:
            self.q.put_nowait((path, body))
        except queue.Full:
            self.dropped += 1

    def _run(self):
        while True:
            path, body = self.q.get()
            req = urllib.request.Request(self.endpoint + path, data=json.dumps(body).encode(),
                                         headers={"Content-Type": "application/json"}, method="POST")
            try:
                with urllib.request.urlopen(req, timeout=3) as r:
                    r.read()
                self.sent += 1
            except Exception:
                self.failed += 1
