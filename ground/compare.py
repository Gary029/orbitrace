#!/usr/bin/env python3
"""
compare.py - what containment is worth. Two blind campaigns with the same seed (same faults,
same order, same gaps): one with orbitraced in advise-only mode (it finds and reports but
never acts, the same harm as no monitor at all), one with containment on. For each fault the
campaign tool counted attitude_ctl's jobs from the fault's start to 1 s after its end.

usage: compare.py ADVISE_ANSWERS.csv CONTAIN_ANSWERS.csv [--json out.json]
"""
import argparse
import csv
import json
import statistics

WINDOW_JOBS = 400          # 4 s window at 100 Hz: jobs that should have run
FAULTS = ["inversion", "slow-server", "ai-spike", "nav-search", "drift"]


def load(path):
    return list(csv.DictReader(open(path)))


def summarise(runs):
    out = {}
    for f in FAULTS + ["all"]:
        rs = [r for r in runs if f == "all" or r["fault"] == f]
        if not rs:
            continue
        misses = [int(r["misses"]) for r in rs]
        skipped = [max(0, WINDOW_JOBS - int(r["jobs"])) for r in rs]
        worst = [float(r["worst_ms"]) for r in rs]
        out[f] = {"runs": len(rs), "misses": sum(misses), "skipped": sum(skipped),
                  "lost": sum(misses) + sum(skipped),
                  "worst_ms": max(worst), "median_worst_ms": statistics.median(worst),
                  "wdt_resets": sum(int(r.get("wdt_resets", 0) or 0) for r in rs)}
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("advise")
    ap.add_argument("contain")
    ap.add_argument("--json")
    a = ap.parse_args()
    A, C = load(a.advise), load(a.contain)
    same = [r["fault"] for r in A] == [r["fault"] for r in C]
    sa, sc = summarise(A), summarise(C)

    print("Containment on vs off, same blind fault sequence" + ("" if same else " (WARNING: sequences differ)") + "\n")
    print("A control cycle is lost when attitude_ctl's job missed its 10 ms deadline or never ran;")
    print("counted from each fault's start to 1 s after its end (400 cycles per fault).\n")
    print("| Fault | Runs | Cycles lost, advise only | Cycles lost, contained | Reduction | Worst response, advise / contained | Watchdog resets, advise / contained |")
    print("| --- | --- | --- | --- | --- | --- | --- |")
    for f in FAULTS + ["all"]:
        if f not in sa or f not in sc:
            continue
        x, y = sa[f], sc[f]
        red = f"{100 * (x['lost'] - y['lost']) / x['lost']:.0f} %" if x["lost"] else "-"
        name = "**all faults**" if f == "all" else f
        print(f"| {name} | {x['runs']} | {x['lost']} | {y['lost']} | {red} | "
              f"{x['worst_ms']:.0f} / {y['worst_ms']:.0f} ms | {x['wdt_resets']} / {y['wdt_resets']} |")
    if a.json:
        json.dump({"same_sequence": same, "advise": sa, "contain": sc}, open(a.json, "w"), indent=1)


if __name__ == "__main__":
    main()
