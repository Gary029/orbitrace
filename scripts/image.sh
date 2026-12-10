#!/usr/bin/env bash
# Create and boot the QNX 8.0 QEMU x86_64 target image.
# Usage (after: source scripts/env.sh):
#   bash scripts/image.sh build   # (re)build the image
#   bash scripts/image.sh run     # boot it; keeps running while this terminal stays open
#   bash scripts/image.sh ip      # print the target's IP (from libvirt's DHCP leases)
#   bash scripts/image.sh stop    # stop it
# Check the options your SDP accepts with:  mkqnximage --help=brief
set -euo pipefail
: "${ORBITRACE_IMAGE_DIR:?source scripts/env.sh first}"
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
mkdir -p "$ORBITRACE_IMAGE_DIR"
cd "$ORBITRACE_IMAGE_DIR"

case "${1:-}" in
  build)
    mkqnximage --type=qemu --arch=x86_64 --cpu=2 --hostname=orbitrace \
               --ssh-ident="$HOME/.ssh/id_ed25519.pub" --clean
    ;;
  run)
    bash "$HERE/net-up.sh"
    # WSL2 stops background processes when the launching command exits, so this
    # stays in the foreground while QEMU runs. Boot log: output/qemu.out
    mkqnximage --run=-h 2>&1 | cat
    pid=$(cat output/qemu.pid)
    echo "QNX VM running (QEMU pid $pid). Keep this terminal open; Ctrl+C or 'image.sh stop' to stop."
    trap 'kill "$pid" 2>/dev/null; exit 0' INT TERM
    while kill -0 "$pid" 2>/dev/null; do sleep 5; done
    echo "QNX VM stopped."
    ;;
  ip)   grep -o '"ip-address": "[^"]*"' /var/lib/libvirt/dnsmasq/virbr0.status | tail -1 | cut -d'"' -f4 ;;
  stop) kill "$(cat output/qemu.pid)" 2>/dev/null && echo "stopped" || echo "not running" ;;
  *)    echo "usage: $0 build|run|ip|stop"; exit 2 ;;
esac
