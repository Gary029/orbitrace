"""
record_reports.py - save real AI incident reports next to a replay recording.

    python3 ground/record_reports.py docs/replay/orbitrace-session.jsonl.gz

Runs the analyst (Claude) once on every finding in the recording and writes
<recording>.reports.json. `server.py --replay` then shows those reports, marked
"(recorded)", so anyone can see real AI reports without credentials of their own.
Needs `ant auth login` or ANTHROPIC_API_KEY on the machine that runs this script.
"""
import gzip
import json
import sys
from concurrent.futures import ThreadPoolExecutor

import analyst


def sidecar(path):
    return path[:-len(".jsonl.gz")] + ".reports.json" if path.endswith(".jsonl.gz") else path + ".reports.json"


def main():
    path = sys.argv[1]
    verdicts = {}
    with gzip.open(path, "rt") as f:
        for line in f:
            try:
                _, msg = json.loads(line)
            except (ValueError, EOFError):
                break
            if msg.get("type") == "verdict":
                verdicts.setdefault(str(msg["incident"]), msg)
    with ThreadPoolExecutor(4) as pool:
        reports = dict(zip(verdicts, pool.map(analyst.analyze, verdicts.values())))
    bad = [k for k, r in reports.items() if r.get("source", "").startswith("template")]
    if bad:
        sys.exit(f"no AI report for incidents {bad} ({reports[bad[0]]['source']}): nothing written")
    with open(sidecar(path), "w") as f:
        json.dump(reports, f, indent=1)
    print(f"{len(reports)} reports -> {sidecar(path)}")


if __name__ == "__main__":
    main()
