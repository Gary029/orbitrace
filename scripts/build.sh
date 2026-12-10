#!/usr/bin/env bash
# Cross-compile Orbitrace for QNX 8.0 x86_64.  Run after: source scripts/env.sh
set -euo pipefail
: "${ORBITRACE_ROOT:?source scripts/env.sh first}"
cmake -S "$ORBITRACE_ROOT" -B "$ORBITRACE_ROOT/build/x86_64" \
      -DCMAKE_TOOLCHAIN_FILE="$ORBITRACE_ROOT/cmake/qnx-x86_64.cmake" \
      -DCMAKE_BUILD_TYPE=Release
cmake --build "$ORBITRACE_ROOT/build/x86_64" -j
echo "Built: $ORBITRACE_ROOT/build/x86_64/probe/qnx_probe"
