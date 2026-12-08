#!/usr/bin/env bash
set -euo pipefail

raw=$1
study=$(cd -- "$(dirname -- "$0")" && pwd)
{
  sw_vers
  uname -a
  sysctl -n machdep.cpu.brand_string hw.physicalcpu hw.logicalcpu
  clang++ --version
  python3 --version
  df -h /tmp
} > "$raw/host.log" 2>&1
for cohort in smoke formal control; do
  { date -u; uptime; top -l 2 -s 1 -n 12 -o cpu -stats pid,command,cpu,time,threads; } \
    > "$raw/$cohort-load.log" 2>&1
  candidate="$raw/source-candidate"
  if [[ $cohort == control ]]; then
    candidate="$raw/source-stock"
  fi
  python3 -B "$study/collect.py" "$raw/$cohort" "$raw/source-stock" "$candidate" --cohort "$cohort" \
    > "$raw/$cohort.log" 2> "$raw/$cohort.stderr.log"
done
