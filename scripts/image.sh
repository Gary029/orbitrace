#!/usr/bin/env bash
# Create and boot the QNX 8.0 QEMU x86_64 target image.
# Usage (after: source scripts/env.sh):
#   bash scripts/image.sh build   # (re)build the image
#   bash scripts/image.sh run     # boot it headless in the background
#   bash scripts/image.sh ip      # print the target's IP once booted
#   bash scripts/image.sh stop    # stop it
# Check the options your SDP accepts with:  mkqnximage --help=brief
set -euo pipefail
: "${ORBITRACE_IMAGE_DIR:?source scripts/env.sh first}"
mkdir -p "$ORBITRACE_IMAGE_DIR"
cd "$ORBITRACE_IMAGE_DIR"

case "${1:-}" in
  build)
    mkqnximage --type=qemu --arch=x86_64 --hostname=orbitrace \
               --ssh-ident="$HOME/.ssh/id_ed25519.pub" --clean
    ;;
  run)  mkqnximage --run=-h ;;
  ip)   mkqnximage --getip ;;
  stop) mkqnximage --stop ;;
  *)    echo "usage: $0 build|run|ip|stop"; exit 2 ;;
esac
