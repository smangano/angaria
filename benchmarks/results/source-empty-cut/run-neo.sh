#!/usr/bin/env bash
set -euo pipefail

root=$1
raw=$root/raw
script=$root/source/benchmarks/results/source-empty-cut/collect.py
{
  date -u
  uname -a
  lscpu
  uptime
  df -h /tmp
  g++ --version
  python3 --version
  for cpu in 2 3 4 5 6 7 8 9 10; do
    grep -H . /sys/devices/system/cpu/cpu"$cpu"/topology/{core_id,thread_siblings_list}
  done
} > "$raw/host.log" 2>&1
for cohort in smoke formal control; do
  { date -u; uptime; top -b -n 1 | head -22 || true; } > "$raw/$cohort-load.log" 2>&1
  candidate=$raw/source-candidate
  if [[ $cohort == control ]]; then
    candidate=$raw/source-stock
  fi
  python3 -B "$script" "$raw/$cohort" "$raw/source-stock" "$candidate" --cohort "$cohort" --pin \
    > "$raw/$cohort.log" 2> "$raw/$cohort.stderr.log"
done
