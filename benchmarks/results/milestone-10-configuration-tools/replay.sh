#!/usr/bin/env bash
set -euo pipefail

study=$(cd "$(dirname "$0")" && pwd -P)
workspace=$(mktemp -d)
trap 'rm -rf "$workspace"' EXIT
for host in mac neo; do
  python3 -B "$study/summarize.py" "$study/raw/$host/timings/configuration.stdout.csv" "$workspace/$host.json"
  cmp "$study/$host-timings.json" "$workspace/$host.json"
done
echo "Reconstructed the configuration tool timings on Mac Studio and Neo"
