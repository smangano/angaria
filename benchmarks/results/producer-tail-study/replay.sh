#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$1" && pwd -P)
study="$root/benchmarks/results/producer-tail-study"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

strict="$study/raw/linux-x86-64-strict/evidence/logs/ctest.log"
grep -q 'ProducerLogTest.TailAcquisitionRejectsRollbackBeforeTheLocalIndexCatchesUp.*Passed' "$strict"
grep -q '100% tests passed, 0 tests failed' "$strict"

verify_runner()
{
  local runner=$1
  local original="$study/raw/linux-x86-64-$runner"
  local output="$scratch/linux-x86-64-$runner.json"
  python3 -B "$root/benchmarks/fix_json_receive_ab.py" verify \
    --evidence "$original/fix-json-receive-ab" --summary "$output"
  cmp "$original/summary.json" "$output"
  cmp "$study/summaries/linux-x86-64-$runner.json" "$output"
}

verify_runner 1 & first=$!
verify_runner 2 & second=$!
result=0
wait "$first" || result=1
wait "$second" || result=1
test "$result" = 0

python3 -B "$study/render.py" --output "$scratch/figures" \
  "$scratch/linux-x86-64-1.json" "$scratch/linux-x86-64-2.json"
for runner in 1 2; do
  cmp "$study/tail-validation-$runner.svg" "$scratch/figures/tail-validation-$runner.svg"
  cmp "$study/tail-cpu-$runner.svg" "$scratch/figures/tail-cpu-$runner.svg"
done
cmp "$study/TABLES.md" "$scratch/figures/tables.md"
