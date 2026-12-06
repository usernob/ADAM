#!/usr/bin/env bash
# Run ADAM electrical safety check via ngspice.
set -euo pipefail
cd "$(dirname "$0")/.."
if ! command -v ngspice >/dev/null 2>&1; then
  echo "ngspice not found. Install ngspice first." >&2
  exit 1
fi
ngspice -b sim/safety-check.cir 2>&1 | tee /tmp/adam-safety.log
echo
echo "Full log: /tmp/adam-safety.log"
