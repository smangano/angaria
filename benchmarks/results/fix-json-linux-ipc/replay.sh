#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$1" && pwd -P)
study="$root/benchmarks/results/fix-json-linux-ipc"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

verify_runner()
{
  local runner=$1
  local original="$study/raw/linux-x86-64-$runner"
  local output="$scratch/linux-x86-64-$runner.json"
  python3 -B "$root/benchmarks/fix_json_ipc.py" verify "$original/fix-json" --output "$output"
  cmp "$original/summary.json" "$output"
  cmp "$study/summaries/linux-x86-64-$runner.json" "$output"
}

verify_runner 1 & first=$!
verify_runner 2 & second=$!
result=0
wait "$first" || result=1
wait "$second" || result=1
test "$result" = 0

python3 -B "$root/benchmarks/fix_json_ipc_report.py" --output "$scratch/report" \
  "$scratch/linux-x86-64-2.json" "$scratch/linux-x86-64-1.json"
for runner in 1 2; do
  cmp "$study/fix-json-ipc-$runner.svg" "$scratch/report/fix-json-ipc-$runner.svg"
done
