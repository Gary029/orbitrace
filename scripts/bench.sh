#!/usr/bin/env bash
# Reproduce Orbitrace's results: probe, blind campaign, scoring, monitor overhead.
# Usage (VM running, after: source scripts/env.sh):  bash scripts/bench.sh [runs=30] [seed]
# Writes docs/results/campaign-<seed>.md and .json
set -euo pipefail
: "${ORBITRACE_ROOT:?source scripts/env.sh first}"
RUNS=${1:-30}
SEED=${2:-$(date +%Y%m%d)}
LEASES=/var/lib/libvirt/dnsmasq/virbr0.status
IP="${TARGET_IP:-$(grep -o '"ip-address": "[^"]*"' "$LEASES" | tail -1 | cut -d'"' -f4)}"
SSH=(ssh -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "root@$IP")
SCP=(scp -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)
OUT="$ORBITRACE_ROOT/docs/results"
mkdir -p "$OUT"

bash "$ORBITRACE_ROOT/scripts/build.sh" >/dev/null
bash "$ORBITRACE_ROOT/scripts/deploy.sh" >/dev/null
echo "== probe";    "${SSH[@]}" /data/orbitrace/bin/qnx_probe </dev/null | tee "$OUT/probe-latest.txt" | grep -E 'heartbeat|sporadic|passed'
echo "== start";    "${SSH[@]}" 'rm -f /data/orbitrace/verdicts.jsonl /data/orbitrace/campaign/*; sh /data/orbitrace/bin/target-run.sh start' </dev/null
sleep 15
echo "== campaign ($RUNS blind runs, seed $SEED)"
"${SSH[@]}" "/data/orbitrace/bin/campaign $RUNS $SEED" </dev/null | tail -1
"${SSH[@]}" /data/orbitrace/bin/orbictl status </dev/null | tee "$OUT/status-$SEED.txt" | head -1
"${SCP[@]}" "root@$IP:/data/orbitrace/campaign/answers-$SEED.csv" "$OUT/answers-$SEED.csv"
"${SCP[@]}" "root@$IP:/data/orbitrace/verdicts.jsonl" "$OUT/verdicts-$SEED.jsonl"
python3 "$ORBITRACE_ROOT/ground/score.py" "$OUT/answers-$SEED.csv" "$OUT/verdicts-$SEED.jsonl" \
    --json "$OUT/campaign-$SEED.json" | tee "$OUT/campaign-$SEED.md" | head -1
echo "Results: docs/results/campaign-$SEED.md"
