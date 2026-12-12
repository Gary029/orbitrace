#!/usr/bin/env python3
"""
mcp_server.py - Orbitrace as a Model Context Protocol (MCP) server, read-only.

Lets an AI assistant (Claude Code, Claude Desktop, or any MCP client) answer questions such
as "why did attitude_ctl miss deadlines in the last pass?" by reading the live ground
station: findings with their wait chains, the rate-group table, pass summaries, the space
link, and the blind-campaign results in docs/results.

It is deliberately read-only: no tool injects faults, changes containment or talks to the
target. A person stays in charge of the satellite.

Transport: JSON-RPC 2.0 over stdio, one message per line (the MCP stdio transport).
Standard library only. Usage:
    python3 ground/mcp_server.py [--url http://localhost:8080]

Claude Code:   claude mcp add orbitrace -- python3 /path/to/orbitrace/ground/mcp_server.py
Claude Desktop (claude_desktop_config.json):
    {"mcpServers": {"orbitrace": {"command": "python3",
                                  "args": ["/path/to/orbitrace/ground/mcp_server.py"]}}}
"""
import argparse
import glob
import json
import os
import sys
import urllib.request

HERE = os.path.dirname(os.path.abspath(__file__))
RESULTS = os.path.join(os.path.dirname(HERE), "docs", "results")
PROTOCOL = "2025-06-18"
URL = "http://localhost:8080"

CAUSES = {
    "cpu_hog": ("A thread at the same or higher priority used the CPU while the late task was ready.",
                "Cap the culprit with a SCHED_SPORADIC budget (1 ms per 10 ms, 8 s); if the culprit is "
                "itself a periodic task with a longer period but a higher priority, reorder it below the "
                "late task instead (rate-monotonic order)."),
    "priority_inversion": ("The late task waits (directly or through a server) on a lock held by a "
                           "low-priority thread that a middle-priority thread keeps off the CPU: the "
                           "Mars Pathfinder pattern.",
                           "Boost the lock holder to the waiting task's priority until it releases the "
                           "lock (manual priority inheritance)."),
    "slow_server": ("The late task is blocked in MsgSend to a server whose thread is stalled.",
                    "Restart the server through the supervisor (one restart per 5 s)."),
    "self_drift": ("The late task's own CPU time per job has risen and is still rising; no other "
                   "thread is to blame.", "Advice only: the task itself must be fixed."),
    "platform_stall": ("orbitraced's own 2 ms sampler on the other CPU was held off at the same "
                       "moment: the whole machine lost time (hypervisor, firmware), not a task.",
                       "No action on the flight software."),
    "hung": ("The task has been inside one job for over 10 times its normal response, using almost "
             "no CPU, with no wait chain to another thread: it waits for something that will never "
             "come, typically corrupted state such as a radiation upset (single-event upset).",
             "Restart that task through the supervisor; a fresh process clears the corrupted state. "
             "Allowed even for a critical task, since it is already not doing its job."),
    "runaway": ("The task has been inside one job for over 10 times its normal response and used "
                "most of the CPU: its job never ends (a corrupted loop bound or state).",
                "Restart that task through the supervisor, before the hardware watchdog resets the "
                "whole computer."),
    "unknown": ("No consistent wait chain or CPU culprit in the samples.", "Advice only."),
}


def api_state():
    with urllib.request.urlopen(URL + "/api/state", timeout=5) as r:
        return json.loads(r.read().decode())


def compact_finding(v, s):
    d = next((x for x in s.get("downlinked", []) if x.get("rec", {}).get("i") == v["incident"]
              and x.get("rec", {}).get("kind") == "finding"), None)
    return {
        "incident": v["incident"], "at_s": round(v.get("detect_ms", 0) / 1000, 1),
        "late_task": v["late_task"], "late_ms": round(v["late_ms"], 1), "deadline_ms": v["deadline_ms"],
        "cause": v["cause"], "culprit": v.get("culprit") or None, "lock": v.get("lock") or None,
        "preempted_by": v.get("second") or None, "action": v.get("action"),
        "mission_mode": v.get("sat_mode"), "evidence": f'{v.get("agree")} of {v.get("samples")} samples',
        "downlinked": {"pass": d["pass"], "after_s": d["waited_s"]} if d else None,
    }


# ---------------------------------------------------------------- tools
def t_get_status(args):
    s = api_state()
    t = s.get("tick") or {}
    tasks = [{"task": x["name"], "period_ms": x.get("period_ms"), "priority": x.get("prio"),
              "critical": bool(x.get("critical")), "cpu_per_job_ms": x.get("run_ms"),
              "p95_response_ms": x.get("p95"), "deadline_ms": x.get("deadline_ms"),
              "misses": x.get("misses"), "at_risk": bool(x.get("risk"))} for x in t.get("tasks", [])]
    return {
        "link": {"target": s.get("target"), "seconds_since_data": s.get("link_age")},
        "uptime_s": t.get("t"), "containment": t.get("mode"), "mission": t.get("sat"),
        "watchdog": t.get("wdt"), "incidents": t.get("incidents"), "escalations": t.get("escalations"),
        "monitor_cpu_percent": t.get("daemon_cpu"), "rate_groups": tasks,
        "schedulability": t.get("sched"), "space_link": t.get("dl"),
        "space_link_packet_errors": s.get("link_errors"),
        "worst_case_estimates": [{"task": x["name"], "response_exceeded_once_in_1e9_jobs_ms": x.get("pwcet_ms"),
                                  "deadline_miss_probability_per_job": x.get("p_miss"),
                                  "blocks_of_50_jobs": x.get("evt_blocks")}
                                 for x in t.get("tasks", []) if x.get("pwcet_ms", -1) >= 0],
        "locks": t.get("locks"),
    }


def t_list_findings(args):
    s = api_state()
    vs = s.get("verdicts", [])
    if args.get("cause"):
        vs = [v for v in vs if v["cause"] == args["cause"]]
    if args.get("task"):
        vs = [v for v in vs if args["task"] in (v["late_task"], v.get("culprit"))]
    n = max(1, min(int(args.get("limit", 10)), 50))
    return {"total_matching": len(vs), "findings": [compact_finding(v, s) for v in vs[-n:][::-1]]}


def t_get_finding(args):
    s = api_state()
    inc = int(args["incident"])
    v = next((x for x in s.get("verdicts", []) if x["incident"] == inc), None)
    if not v:
        return {"error": f"finding {inc} is not in the ground station's memory (it keeps the last 200)"}
    out = compact_finding(v, s)
    out["wait_chain"] = v.get("chain", [])
    out["trigger"] = v.get("reason")
    out["verdict_ms_after_risk"] = v.get("blame_ms")
    out["black_box_trace"] = v.get("blackbox")
    out["cause_explained"], out["containment_rule"] = CAUSES.get(v["cause"], CAUSES["unknown"])
    r = (s.get("reports") or {}).get(str(inc)) or (s.get("reports") or {}).get(inc)
    if r:
        out["incident_report"] = r
    return out


def t_pass_summaries(args):
    s = api_state()
    sums = [{"pass": d["pass"], "packet": (d.get("packet") or {}).get("pus"), **d["rec"]}
            for d in s.get("downlinked", []) if d.get("rec", {}).get("kind") == "summary"]
    n = max(1, min(int(args.get("limit", 5)), 20))
    return {"summaries": sums[-n:][::-1],
            "note": "Built on board at the start of each ground pass, sent before the individual findings."}


def t_escalations(args):
    s = api_state()
    return {"escalations": s.get("escalations", [])[-10:][::-1],
            "note": "Orbitrace asks the mission's mode manager for safe mode; the mode manager decides."}


def t_campaign_results(args):
    out = []
    for p in sorted(glob.glob(os.path.join(RESULTS, "campaign-*.json"))):
        seed = os.path.basename(p)[9:-5]
        try:
            j = json.load(open(p))
        except ValueError:
            continue
        out.append({"seed": seed, "correct": j.get("correct"), "runs": j.get("runs"),
                    "false_alarms": j.get("false_alarms"), "platform_stalls": j.get("platform_stalls"),
                    "verdict_latency_ms": j.get("latency_ms")})
    comp = []
    for p in sorted(glob.glob(os.path.join(RESULTS, "containment-*.json"))):
        try:
            comp.append({"file": os.path.basename(p), **json.load(open(p))})
        except ValueError:
            pass
    return {"blind_campaigns": out, "containment_comparisons": comp,
            "method": "Faults are picked at random by tools/campaign; the answer key is hidden from "
                      "orbitraced and scored afterwards by ground/score.py. A verdict counts for a run when "
                      "its evidence window overlaps the fault window (start to end + 1 s)."}


def t_explain_cause(args):
    c = args.get("cause", "")
    if c not in CAUSES:
        return {"causes": {k: v[0] for k, v in CAUSES.items()}}
    what, act = CAUSES[c]
    return {"cause": c, "what_it_means": what, "what_orbitrace_does": act}


TOOLS = [
    ("get_status", "Live state of the satellite target as seen by the Orbitrace ground station: link, "
     "mission mode, containment mode, watchdog margin, each rate group's period, priority, CPU per job, "
     "p95 response and missed deadlines, schedulability against the rate-monotonic bound, the space-link "
     "pass state, and shared locks.", {}, t_get_status),
    ("list_findings", "Recent Orbitrace findings, newest first: which task was late, by how much, the cause, "
     "the culprit thread, the action taken and whether it has been downlinked.",
     {"limit": {"type": "integer", "description": "How many (1-50, default 10)"},
      "cause": {"type": "string", "description": "Only this cause, e.g. priority_inversion"},
      "task": {"type": "string", "description": "Only findings where this task was late or was the culprit"}},
     t_list_findings),
    ("get_finding", "One finding in full: the wait chain Orbitrace followed, the trigger, timing evidence, "
     "the containment rule applied, the black-box trace file, and the incident report if one was written.",
     {"incident": {"type": "integer", "description": "Finding number"}}, t_get_finding),
    ("get_pass_summaries", "The on-board summaries sent at the start of each ground pass: findings by cause, "
     "escalations, the most serious finding, missed deadlines per critical task, watchdog margin.",
     {"limit": {"type": "integer", "description": "How many (1-20, default 5)"}}, t_pass_summaries),
    ("get_escalations", "Times Orbitrace asked for safe mode, and why (containment failed, or the watchdog was "
     "close to expiring).", {}, t_escalations),
    ("get_campaign_results", "Published blind fault-campaign scores and the containment on/off comparison, "
     "read from docs/results.", {}, t_campaign_results),
    ("explain_cause", "What a cause class means and what Orbitrace does about it. Without a cause, lists all.",
     {"cause": {"type": "string", "description": "e.g. cpu_hog, priority_inversion, slow_server, self_drift, platform_stall, hung, runaway"}},
     t_explain_cause),
]


def tool_list():
    return [{"name": n, "description": d, "annotations": {"readOnlyHint": True},
             "inputSchema": {"type": "object", "properties": p, "additionalProperties": False,
                             **({"required": ["incident"]} if n == "get_finding" else {})}}
            for n, d, p, _ in TOOLS]


# ---------------------------------------------------------------- JSON-RPC over stdio
def reply(id_, result=None, error=None):
    msg = {"jsonrpc": "2.0", "id": id_}
    if error:
        msg["error"] = error
    else:
        msg["result"] = result
    sys.stdout.write(json.dumps(msg) + "\n")
    sys.stdout.flush()


def handle(req):
    m, id_, params = req.get("method"), req.get("id"), req.get("params") or {}
    if id_ is None:                       # a notification (e.g. notifications/initialized): no reply
        return
    if m == "initialize":
        reply(id_, {"protocolVersion": params.get("protocolVersion", PROTOCOL),
                    "capabilities": {"tools": {"listChanged": False}},
                    "serverInfo": {"name": "orbitrace", "version": "1.0.0"},
                    "instructions": "Read-only access to the Orbitrace ground station for a QNX satellite "
                                    "flight-software demo. Start with get_status, then list_findings and "
                                    "get_finding for details. Times are seconds since orbitraced started."})
    elif m == "ping":
        reply(id_, {})
    elif m == "tools/list":
        reply(id_, {"tools": tool_list()})
    elif m == "tools/call":
        name, args = params.get("name"), params.get("arguments") or {}
        fn = next((f for n, _, _, f in TOOLS if n == name), None)
        if not fn:
            return reply(id_, error={"code": -32602, "message": f"unknown tool {name}"})
        try:
            out = fn(args)
            reply(id_, {"content": [{"type": "text", "text": json.dumps(out, indent=1)}],
                        "structuredContent": out, "isError": False})
        except Exception as e:            # the ground station is down, or bad arguments
            reply(id_, {"content": [{"type": "text", "text": f"{type(e).__name__}: {e}. Is the ground "
                                     f"station running at {URL}?"}], "isError": True})
    else:
        reply(id_, error={"code": -32601, "message": f"method not found: {m}"})


def main():
    global URL
    ap = argparse.ArgumentParser()
    ap.add_argument("--url", default=os.environ.get("ORBITRACE_URL", URL))
    URL = ap.parse_args().url.rstrip("/")
    for line in sys.stdin:
        line = line.strip()
        if not line:
            continue
        try:
            req = json.loads(line)
        except ValueError:
            reply(None, error={"code": -32700, "message": "parse error"})
            continue
        for r in (req if isinstance(req, list) else [req]):
            handle(r)


if __name__ == "__main__":
    main()
