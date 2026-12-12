#!/bin/bash
# run.sh - run every CBMC proof for daemon/actuate.c and print a pass/fail table.
# Installs nothing: needs `cbmc` on PATH (developed with CBMC 5.12, Ubuntu 22.04 package).
# Usage: bash verify/run.sh [name-filter]      logs go to verify/results/<name>.log
# A full run takes about an hour and up to ~4 GB RAM per proof (P1, P3, P4 dominate).
cd "$(dirname "$0")" || exit 2
command -v cbmc >/dev/null || { echo "cbmc not found (apt-get install cbmc)"; exit 2; }
mkdir -p results
FILTER="${1:-}"

INC="-I stubs -I ../daemon -I ../lib/liborbitrace"
MEM="--bounds-check --pointer-check --signed-overflow-check --div-by-zero-check"

# name | expected | harness | extra flags
U="--unwind 17 --unwinding-assertions"
PROOFS=(
  "P1-raw|PASS|p1_critical.c|$U"
  "P1-blame|PASS|p1_critical.c|$U -DM_BLAME_CONTRACT"
  "P1-fresh|PASS|p1_critical.c|$U -DM_BLAME_CONTRACT -DM_BLAME_FRESH"
  "P2|PASS|p2_advise.c|$U $MEM"
  "P3|PASS|p3_tables.c|--unwind 33 --unwinding-assertions $MEM"
  "P4-call|PASS|p4_undo.c|$U $MEM"
  "P4-state|PASS|p4_undo.c|$U -DM_RESTORE_OK -DK=2"
  "P5|PASS|p5_escalate.c|$U $MEM"
  "P5-clock>0|PASS|p5_escalate.c|$U $MEM -DM_CLOCK_POSITIVE"
  "P6|PASS|p6_eventaction.c|$U $MEM"
)

printf "%-12s %-8s %-8s %-7s %s\n" PROOF RESULT EXPECTED TIME "FAILED PROPERTIES"
for row in "${PROOFS[@]}"; do
  IFS='|' read -r name expect file flags <<< "$row"
  [ -n "$FILTER" ] && [[ "$name" != *"$FILTER"* ]] && continue
  log="results/${name//>/gt}.log"
  t0=$(date +%s)
  # shellcheck disable=SC2086
  cbmc $INC $flags "$file" > "$log" 2>&1
  t1=$(date +%s)
  if grep -q "VERIFICATION SUCCESSFUL" "$log"; then res=PASS
  elif grep -q "VERIFICATION FAILED" "$log"; then res=FAIL
  else res=ERROR; fi
  failed=$(grep -E '\*\*\* .*FAILURE|: FAILURE$' "$log" | sed -E 's/^\[[^]]*\] //; s/ line [0-9]+ [^:]*:? ?/ /' | sort -u | tr '\n' ';' | cut -c1-200)
  printf "%-12s %-8s %-8s %-7s %s\n" "$name" "$res" "$expect" "$((t1-t0))s" "$failed"
done
