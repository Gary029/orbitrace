#!/usr/bin/env bash
# Copy Orbitrace and the demo flight software to the running QNX target.
# Usage (after: source scripts/env.sh, and the image is running):
#   bash scripts/deploy.sh            # copy everything to /data/orbitrace on the target
#   bash scripts/deploy.sh probe      # copy and run the day-1 probe only
#   TARGET_IP=192.168.122.24 bash scripts/deploy.sh
set -euo pipefail
: "${ORBITRACE_ROOT:?source scripts/env.sh first}"
# Target IP: TARGET_IP if set, else the DHCP lease libvirt handed to the QNX VM.
LEASES=/var/lib/libvirt/dnsmasq/virbr0.status
IP="${TARGET_IP:-$(grep -o '"ip-address": "[^"]*"' "$LEASES" 2>/dev/null | tail -1 | cut -d'"' -f4)}"
[ -n "$IP" ] || { echo "No target IP: is the VM running? (bash scripts/image.sh run)"; exit 1; }
B="$ORBITRACE_ROOT/build/x86_64"
SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR)
echo "Target: root@$IP"

if [ "${1:-}" = probe ]; then
    scp "${SSH_OPTS[@]}" "$B/probe/qnx_probe" "root@$IP:/tmp/qnx_probe"
    ssh "${SSH_OPTS[@]}" "root@$IP" /tmp/qnx_probe | tee "$ORBITRACE_ROOT/build/probe-result.txt"
    exit 0
fi

# Stop a running system first: QNX refuses to overwrite a running executable.
ssh "${SSH_OPTS[@]}" "root@$IP" \
    'mkdir -p /data/orbitrace/bin; [ -f /data/orbitrace/bin/target-run.sh ] && sh /data/orbitrace/bin/target-run.sh stop >/dev/null 2>&1; sleep 1; rm -f /data/orbitrace/*.kev' </dev/null
scp "${SSH_OPTS[@]}" \
    "$B/daemon/orbitraced" "$B/tools/orbictl" "$B/tools/campaign" "$B/tools/otbench" "$B/tools/clkskew" \
    "$B/demo/fsw/attitude_ctl" "$B/demo/fsw/bus_server" "$B/demo/fsw/ai_detector" \
    "$B/demo/fsw/hk_logger" "$B/demo/fsw/telemetry_replay" "$B/demo/fsw/fsw_launch" \
    "$B/demo/fsw/fsw_inject" "$B/demo/fsw/nav_filter" "$B/demo/fsw/mem_scrub" \
    "$B/demo/fsw/mode_mgr" "$B/probe/qnx_probe" "$ORBITRACE_ROOT/scripts/target-run.sh" \
    "root@$IP:/data/orbitrace/bin/"
if [ -f "$B/inversion" ]; then   # codelab program, if built
    scp "${SSH_OPTS[@]}" "$B/inversion" "root@$IP:/data/orbitrace/bin/"
fi
if [ -f "$ORBITRACE_ROOT/data/opssat.csv" ]; then
    scp "${SSH_OPTS[@]}" "$ORBITRACE_ROOT/data/opssat.csv" "root@$IP:/data/orbitrace/opssat.csv"
fi
echo "Deployed to /data/orbitrace/bin. Start: ssh root@$IP sh /data/orbitrace/bin/target-run.sh start"
