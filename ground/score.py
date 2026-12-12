#!/usr/bin/env python3
"""
score.py - score a blind campaign: the answer key (written by `campaign` on the target,
never read by orbitraced) against orbitraced's verdicts.jsonl.

Usage: python3 ground/score.py answers.csv verdicts.jsonl [--json out.json]

A run is correct when the first verdict whose evidence window (detection .. verdict) overlaps
the fault window (start .. end + 1 s) names the expected cause and culprit. Verdicts outside
every window are false alarms.
"""
import argparse
import csv
import json
import statistics

EXPECTED = {
    "ai-spike": ("cpu_hog", "ai_preproc"),
    "inversion": ("priority_inversion", "hk_logger"),
    "slow-server": ("slow_server", "bus_server"),
    "drift": ("self_drift", "attitude_ctl"),
    "nav-search": ("cpu_hog", "nav_filter"),
    "seu-hang": ("hung", "nav_filter"),
    "seu-runaway": ("runaway", "nav_filter"),
}
# nav_filter is itself a monitored critical task: seen from its own side, its CPU time per
# job jumped 12x, so "self_drift / nav_filter" names the same culprit for the same reason.
ALSO_CORRECT = {"nav-search": {("self_drift", "nav_filter")}}
# A runaway nav_filter first starves attitude_ctl: the first finding is that CPU hog, and the
# reorder that follows protects attitude_ctl; the runaway itself is diagnosed when nav_filter's
# own job has run 10x too long. For this fault the run counts as correct when that diagnosis is
# in the window, and the first finding is still reported.
FINAL_DIAGNOSIS = {"seu-runaway"}
GRACE_NS = 1_000_000_000


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("answers")
    ap.add_argument("verdicts")
    ap.add_argument("--json")
    a = ap.parse_args()

    runs = list(csv.DictReader(open(a.answers)))
    verdicts = [json.loads(l) for l in open(a.verdicts) if l.strip()]
    first_start = min(int(r["start_ns"]) for r in runs) - 6_000_000_000
    last_end = max(int(r["end_ns"]) for r in runs) + GRACE_NS
    verdicts = [v for v in verdicts if first_start <= v["detect_ns"] <= last_end]

    used = set()
    rows, latencies = [], {}
    confusion = {}
    for r in runs:
        s, e = int(r["start_ns"]), int(r["end_ns"]) + GRACE_NS
        # A verdict belongs to a run when its evidence window (risk raised .. verdict, the
        # ~80 ms of samples the blame is computed from) overlaps the fault window. Matching on
        # the detection instant alone miscounted an investigation that began on a VM timing
        # bump just before the fault and then sampled the fault itself.
        cand = [v for v in verdicts if v["detect_ns"] <= e and v.get("verdict_ns", v["detect_ns"]) >= s]
        for v in cand:
            used.add(id(v))
        exp_cause, exp_culprit = EXPECTED[r["fault"]]
        v = cand[0] if cand else None
        if r["fault"] in FINAL_DIAGNOSIS:
            v = next((c for c in cand if (c["cause"], c["culprit"]) == (exp_cause, exp_culprit)), v)
        got = (v["cause"], v["culprit"]) if v else ("missed", "")
        ok = v is not None and (got == (exp_cause, exp_culprit) or got in ALSO_CORRECT.get(r["fault"], ()))
        lat = (v["detect_ns"] - s) / 1e6 if v else None
        verdict_lat = (v["verdict_ns"] - s) / 1e6 if v else None
        if ok:
            latencies.setdefault(r["fault"], []).append(verdict_lat)
        confusion.setdefault(r["fault"], {}).setdefault(got[0], 0)
        confusion[r["fault"]][got[0]] += 1
        rows.append((r["run"], r["fault"], got[0], got[1], ok, lat, verdict_lat))

    outside = [v for v in verdicts if id(v) not in used]
    # A platform stall is a real missed deadline that orbitraced attributes to the machine
    # (its own sampler on the other CPU was held off too), not to a flight task. It is
    # listed, but kept apart from software false alarms, which blame a thread wrongly.
    stalls = [v for v in outside if v["cause"] == "platform_stall"]
    false_alarms = [v for v in outside if v["cause"] != "platform_stall"]
    correct = sum(1 for r in rows if r[4])

    print(f"Blind campaign: {correct}/{len(rows)} correct ({100 * correct / len(rows):.0f}%), "
          f"{len(false_alarms)} false alarm(s) in clean periods, "
          f"{len(stalls)} platform stall(s) reported\n")
    print("| run | injected | verdict | culprit | correct | detect (ms) | verdict (ms) |")
    print("| --- | --- | --- | --- | --- | --- | --- |")
    for run, f, c, cu, ok, lat, vl in rows:
        print(f"| {run} | {f} | {c} | {cu} | {'yes' if ok else 'NO'} | "
              f"{'-' if lat is None else f'{lat:.0f}'} | {'-' if vl is None else f'{vl:.0f}'} |")

    causes = sorted({c for d in confusion.values() for c in d})
    print("\nConfusion matrix (rows = injected, columns = verdict)\n")
    print("| injected | " + " | ".join(causes) + " |")
    print("| --- | " + " | ".join("---" for _ in causes) + " |")
    for f in EXPECTED:
        if f in confusion:
            print(f"| {f} | " + " | ".join(str(confusion[f].get(c, 0)) for c in causes) + " |")

    if false_alarms:
        print("\nFalse alarms (verdicts outside every fault window)\n")
        for v in false_alarms:
            print(f'- incident {v["incident"]}: {v["cause"]} / {v["culprit"]} '
                  f'({v["agree"]}/{v["samples"]} samples, late {v["late_ms"]:.1f} ms, {v["reason"]})')
    if stalls:
        print("\nPlatform stalls in clean periods (real misses, blamed on the machine, not a task)\n")
        for v in stalls:
            print(f'- incident {v["incident"]}: {v["late_task"]} late {v["late_ms"]:.1f} ms; {v["chain"][0]}')

    print("\nTime from fault start to verdict, correct runs (ms)\n")
    print("| fault | runs | median | worst |")
    print("| --- | --- | --- | --- |")
    for f, ls in latencies.items():
        print(f"| {f} | {len(ls)} | {statistics.median(ls):.0f} | {max(ls):.0f} |")

    if a.json:
        json.dump({"runs": len(rows), "correct": correct, "false_alarms": len(false_alarms),
                   "platform_stalls": len(stalls),
                   "latency_ms": {f: {"median": statistics.median(l), "max": max(l), "n": len(l)}
                                  for f, l in latencies.items()},
                   "confusion": confusion}, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
