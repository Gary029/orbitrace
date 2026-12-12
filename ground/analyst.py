"""
analyst.py - F7 AI incident analyst (ground side only, never in the flight path).

Turns an Orbitrace verdict (plus the recent timing context) into a plain-English incident
report with a suggested fix, using Claude through the Anthropic Python SDK with a JSON
schema so every report has the same fields. Every claim must cite evidence ids (E1, E2...)
taken from the verdict. With no SDK or no credentials it falls back to a fixed template,
so the dashboard never depends on a network call.

Credentials: `ant auth login` (Claude Console sign-in) or ANTHROPIC_API_KEY.
"""
import json
import os

MODEL = os.environ.get("ORBITRACE_MODEL", "claude-opus-5-5")

REPORT_SCHEMA = {
    "type": "object",
    "properties": {
        "summary": {"type": "string"},
        "timeline": {"type": "array", "items": {"type": "string"}},
        "root_cause": {"type": "string"},
        "evidence_refs": {"type": "array", "items": {"type": "string"}},
        "suggested_fix": {"type": "string"},
        "confidence": {"type": "string", "enum": ["low", "medium", "high"]},
        "agrees_with_orbitrace": {"type": "boolean"},
    },
    "required": ["summary", "timeline", "root_cause", "evidence_refs", "suggested_fix",
                 "confidence", "agrees_with_orbitrace"],
    "additionalProperties": False,
}

SYSTEM = (
    "You are the incident analyst for Orbitrace, a timing-forensics monitor running on a "
    "satellite's QNX 8.0 flight computer. You receive one incident: the deterministic verdict "
    "Orbitrace made on board (cause, culprit thread, wait chain, action taken) and numbered "
    "evidence items. Write for a mission operator who is not a real-time expert: short, "
    "concrete, no jargon without a one-line explanation. Use only the evidence given; cite "
    "evidence ids like E1 in evidence_refs for every claim. Suggest one concrete code or "
    "configuration fix (for a priority inversion on QNX, PTHREAD_PRIO_INHERIT on the mutex is "
    "the standard fix; for a CPU hog, a lower priority or a sporadic budget; for a slow server, "
    "moving slow work out of the request path). Set agrees_with_orbitrace to false if the "
    "evidence points to a different root cause than the verdict."
)


def evidence(v):
    items = [
        f'late task {v["late_task"]} ran {v["late_ms"]:.1f} ms against a {v["deadline_ms"]:.0f} ms deadline',
        f'trigger: {v["reason"]}',
        f'verdict cause {v["cause"]}, culprit {v["culprit"]} (prio {v["culprit_prio"]})',
    ]
    if v.get("second"):
        items.append(f'pre-empting thread {v["second"]} (prio {v["second_prio"]})')
    if v.get("lock"):
        items.append(f'lock on the wait path: {v["lock"]}')
    items += [f"wait chain: {c}" for c in v.get("chain", [])]
    items.append(f'{v["agree"]} of {v["samples"]} thread-state samples agree')
    items.append(f'action taken on board: {v["action"]}')
    if v.get("blackbox"):
        items.append(f'black box trace saved: {v["blackbox"]}')
    return [f"E{i + 1}: {t}" for i, t in enumerate(items)]


FIXES = {
    "cpu_hog": "Lower the culprit's priority below the critical task, or give it a sporadic "
               "scheduling budget permanently.",
    "priority_inversion": "Create the shared mutex with PTHREAD_PRIO_INHERIT (the QNX default) "
                          "instead of PTHREAD_PRIO_NONE, or shorten the work done while holding it.",
    "slow_server": "Move slow work (flash writes, sleeps) out of the server's request path, or "
                   "answer the client first and do the slow work afterwards.",
    "lock_holder": "Shorten the critical section held by the lock holder.",
    "self_drift": "Profile the late task: its own computation is growing; check inputs and "
                  "algorithm complexity.",
    "hung": "Find what corrupted the task's state: add EDAC/ECC coverage or a checksum on the "
            "state it waits on, and a per-task heartbeat so the stuck task is restarted at once.",
    "runaway": "Bound every loop in the task (a maximum iteration count), protect loop limits "
               "with checksums or triple redundancy, and keep the restart supervisor in place.",
    "unknown": "Inspect the black box trace around the incident in the QNX System Profiler.",
    "platform_stall": "No flight software change: the processor itself lost time. Check the "
                      "hypervisor or board firmware (SMIs, power management) for latency spikes.",
}
RM_FIX = ("Give the shorter-period task the higher priority (rate-monotonic order). The culprit's "
          "longer period should rank below the task it starved; then its long jobs cannot block it.")


def template(v):
    ev = evidence(v)
    culprit = v["culprit"] or "an unidentified thread"
    summary = {
        "cpu_hog": f'{v["late_task"]} was delayed because {culprit} used the CPU at a higher or equal priority.',
        "priority_inversion": f'{v["late_task"]} waited on {v["lock"]}, held by low-priority {culprit}, '
                              f'which was itself pre-empted by {v["second"] or "a middle-priority thread"}.',
        "slow_server": f'{v["late_task"]} was blocked waiting for a reply from {culprit}, which was stalled.',
        "lock_holder": f'{v["late_task"]} waited on a lock held by {culprit}.',
        "self_drift": f'{v["late_task"]} itself is taking longer per job; no other thread is to blame.',
        "hung": f'{v["late_task"]} stopped in the middle of a job, using no CPU and waiting on '
                'something no thread will deliver: its own state is corrupted.',
        "runaway": f'{v["late_task"]} never finished its job and kept the CPU: a loop that does '
                   'not end, from corrupted state.',
        "platform_stall": f'{v["late_task"]} missed its deadline while the whole machine stalled; '
                          'no flight thread is to blame.',
    }.get(v["cause"], f'{v["late_task"]} was late; the cause could not be determined.')
    rm = v.get("rm_fix")
    if rm:
        summary += f' {culprit} has a longer period than {v["late_task"]} but a higher priority.'
    return {
        "summary": summary,
        "timeline": [e.split(": ", 1)[1] for e in ev[:4]],
        "root_cause": v["cause"].replace("_", " ") + (" (rate-monotonic order broken)" if rm else ""),
        "evidence_refs": [e.split(":")[0] for e in ev[:3]],
        "suggested_fix": RM_FIX if rm else FIXES.get(v["cause"], FIXES["unknown"]),
        "confidence": "medium",
        "agrees_with_orbitrace": True,
        "source": "template (no Claude credentials)",
    }


def analyze(v):
    """Return a report dict for verdict v. Never raises."""
    try:
        import anthropic  # optional dependency
    except ImportError:
        return template(v)
    try:
        client = anthropic.Anthropic()
        prompt = ("Incident evidence:\n" + "\n".join(evidence(v)) +
                  "\n\nOrbitrace verdict JSON:\n" + json.dumps(v, indent=1))
        resp = client.beta.messages.create(
            model=MODEL,
            max_tokens=16000,
            betas=["server-side-fallback-2026-07-01"],
            fallbacks="default",
            output_config={"effort": "medium",
                           "format": {"type": "json_schema", "schema": REPORT_SCHEMA}},
            system=SYSTEM,
            messages=[{"role": "user", "content": prompt}],
        )
        if resp.stop_reason == "refusal":
            return template(v)
        text = next(b.text for b in resp.content if b.type == "text")
        report = json.loads(text)
        report["source"] = f"Claude ({resp.model})"
        return report
    except Exception as e:  # no credentials, network, API error: never break the demo
        r = template(v)
        r["source"] = f"template ({type(e).__name__})"
        return r
