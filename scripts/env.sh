#!/usr/bin/env bash
# Source this file:  source scripts/env.sh
# Loads the QNX SDP 8.0 environment (qcc, mkqnximage, QNX_TARGET, QNX_HOST).
QNX_SDP_DIR="${QNX_SDP_DIR:-$HOME/qnx800}"
if [ ! -f "$QNX_SDP_DIR/qnxsdp-env.sh" ]; then
    echo "qnxsdp-env.sh not found in $QNX_SDP_DIR."
    echo "Set QNX_SDP_DIR to your SDP 8.0 install folder and source again."
    return 1 2>/dev/null || exit 1
fi
# shellcheck disable=SC1091
source "$QNX_SDP_DIR/qnxsdp-env.sh"
export ORBITRACE_ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
export ORBITRACE_IMAGE_DIR="$ORBITRACE_ROOT/build/qemu"
echo "QNX_HOST=$QNX_HOST"
echo "QNX_TARGET=$QNX_TARGET"
