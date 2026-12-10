#!/usr/bin/env bash
# Copy the built binaries to the running QNX target and run the day-1 probe.
# Usage (after: source scripts/env.sh, and the image is running):
#   bash scripts/deploy.sh            # copy + run qnx_probe
#   TARGET_IP=10.0.2.15 bash scripts/deploy.sh
set -euo pipefail
: "${ORBITRACE_ROOT:?source scripts/env.sh first}"
# Target IP: TARGET_IP if set, else the DHCP lease libvirt handed to the QNX VM.
LEASES=/var/lib/libvirt/dnsmasq/virbr0.status
IP="${TARGET_IP:-$(grep -o '"ip-address": "[^"]*"' "$LEASES" 2>/dev/null | tail -1 | cut -d'"' -f4)}"
[ -n "$IP" ] || { echo "No target IP: is the VM running? (bash scripts/image.sh run)"; exit 1; }
BIN="$ORBITRACE_ROOT/build/x86_64/probe/qnx_probe"
SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null)

echo "Target: root@$IP"
scp "${SSH_OPTS[@]}" "$BIN" "root@$IP:/tmp/qnx_probe"
ssh "${SSH_OPTS[@]}" "root@$IP" /tmp/qnx_probe | tee "$ORBITRACE_ROOT/build/probe-result.txt"
echo "Saved: build/probe-result.txt"
