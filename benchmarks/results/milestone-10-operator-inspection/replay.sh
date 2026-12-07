#!/usr/bin/env bash
set -euo pipefail

study=$(cd "$(dirname "$0")" && pwd -P)
workspace=$(mktemp -d)
trap 'rm -rf "$workspace"' EXIT
for host in mac neo; do
  for run in timings timings-confirmation; do
    python3 -B "$study/summarize.py" "$study/raw/$host/$run" "$workspace/$host-$run.json"
    cmp "$study/$host-$run.json" "$workspace/$host-$run.json"
  done
done
echo "Reconstructed both ownership timing runs on Mac Studio and Neo"
