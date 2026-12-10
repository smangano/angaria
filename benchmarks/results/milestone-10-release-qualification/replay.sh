#!/usr/bin/env bash
set -euo pipefail

study=$(cd "$(dirname "$0")" && pwd -P)
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT
if (($# == 0)); then set -- mac neo linux-x86; fi

for host in "$@"; do
  case "$host" in
    mac|neo|linux-x86) ;;
    *) echo "Unknown qualification host: $host" >&2; exit 2 ;;
  esac
  raw="$study/raw/$host"
  python3 -B "$study/transport.py" verify "$raw/measurements/transport" "$scratch/$host-transport.json"
  cmp "$study/$host-transport.json" "$scratch/$host-transport.json"
  python3 -B "$study/composed.py" verify "$raw/measurements/composed" "$scratch/$host-composed.json"
  cmp "$study/$host-composed.json" "$scratch/$host-composed.json"
  volume="$raw/functional/isolated-volume.log"
  if [[ "$host" == linux-x86 ]]; then volume="$raw/isolated-volume.log"; fi
  grep -F 'Known-unaccepted send at real volume exhaustion after ' "$volume"
  grep -Fq '[  PASSED  ] 1 test.' "$volume"
  if [[ "$host" != linux-x86 ]]; then
    python3 -B "$study/disk_growth.py" verify "$raw/disk-growth"
    cmp "$study/$host-disk-growth.json" "$raw/disk-growth/summary.json"
  fi
  echo "Reconstructed the Step 10.5 summaries for $host"
done
