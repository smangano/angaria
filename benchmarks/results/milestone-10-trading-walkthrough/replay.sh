#!/usr/bin/env bash
set -euo pipefail

study=$(cd "$(dirname "$0")" && pwd -P)
workspace=$(mktemp -d)
trap 'rm -rf "$workspace"' EXIT
for host in mac neo; do
  python3 -B "$study/measure.py" verify "$study/raw/$host/timings" "$workspace/$host.json"
  cmp "$study/$host-timings.json" "$workspace/$host.json"
done
echo "Reconstructed the trading walkthrough timings on Mac Studio and Neo"
