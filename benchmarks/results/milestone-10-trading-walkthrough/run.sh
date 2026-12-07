#!/usr/bin/env bash
set -euo pipefail

python=$1
build=$(cd "$2" && pwd -P)
output=$3
pairs=${4:-20}
study=$(cd "$(dirname "$0")" && pwd -P)
root=$(cd "$study/../../.." && pwd -P)
mkdir "$output"
snapshot="$root/benchmarks/results/milestone-8-integration/run-integration.sh"

cp "$build/CMakeCache.txt" "$output/CMakeCache.txt"
for target in angaria_primer_22_trading angaria_inspect; do
  flags="$build/CMakeFiles/$target.dir/flags.make"
  if [[ -f "$flags" ]]; then
    cp "$flags" "$output/$target-flags.make"
  fi
done
bash "$snapshot" snapshot "$output" > "$output/before.log" 2>&1
status=0
"$python" -B "$study/measure.py" collect "$build/angaria_primer_22_trading" "$build/angaria_inspect" "$output" \
  --pairs "$pairs" > "$output/collector.stdout.log" 2> "$output/collector.stderr.log" || status=$?
bash "$snapshot" snapshot "$output" > "$output/after.log" 2>&1
if [[ "$status" != 0 ]]; then
  exit "$status"
fi
"$python" -B "$study/measure.py" verify "$output" "$output/summary.json" \
  > "$output/verifier.stdout.log" 2> "$output/verifier.stderr.log"
