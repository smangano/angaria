#!/usr/bin/env bash
set -euo pipefail
archive_root=${1:?Provide the local archive directory}
log_dir=${2:?Provide a fresh verification log directory}
script_dir=$(cd "$(dirname "$0")" && pwd)
mkdir -p "$log_dir"
cohorts=(one two three)
case "${3:-mac}" in
  mac) cohorts+=(extended-paced extended-unpaced) ;;
  linux-arm64|neo) ;;
  *) printf "Expected mac or linux-arm64\n" >&2; exit 2 ;;
esac
pids=()
for cohort in "${cohorts[@]}"; do
  case "$cohort" in
    extended-paced) verifier="$script_dir/extended_paced.py" ;;
    extended-unpaced) verifier="$script_dir/extended_unpaced.py" ;;
    *) verifier=benchmarks/tier2_transport_ab.py ;;
  esac
  bash benchmarks/run_with_log.sh "$log_dir/replay-$cohort.log" \
    python3 -B "$verifier" verify --output "$archive_root/$cohort" &
  pids+=("$!")
done
status=0
for worker_pid in "${pids[@]}"; do
  wait "$worker_pid" || status=1
done
exit "$status"
