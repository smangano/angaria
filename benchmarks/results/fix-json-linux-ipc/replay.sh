#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$1" && pwd -P)
study="$root/benchmarks/results/fix-json-linux-ipc"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

verify_runner()
{
  local runner=$1
  local original="$study/raw/$runner"
  local output="$scratch/$runner.json"
  python3 -B "$root/benchmarks/fix_json_ipc.py" verify "$original/fix-json" --output "$output"
  cmp "$original/summary.json" "$output"
  cmp "$study/summaries/$runner.json" "$output"
}

outputs=()
pids=()
while IFS= read -r runner; do
  verify_runner "$runner" & pids+=("$!")
  outputs+=("$scratch/$runner.json")
done < "$study/runner-order.txt"
test "${#outputs[@]}" -gt 0
result=0
for pid in "${pids[@]}"; do
  wait "$pid" || result=1
done
test "$result" = 0

python3 -B "$root/benchmarks/fix_json_ipc_report.py" --output "$scratch/report" "${outputs[@]}"
for ((figure = 1; figure <= ${#outputs[@]}; ++figure)); do
  cmp "$study/fix-json-ipc-$figure.svg" "$scratch/report/fix-json-ipc-$figure.svg"
done
