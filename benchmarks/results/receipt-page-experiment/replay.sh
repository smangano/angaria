#!/usr/bin/env bash
set -euo pipefail
study=$(cd "$(dirname "$0")" && pwd -P)
python=${ANGARIA_BENCHMARK_PYTHON:-python3}
work=$1
mkdir "$work"
for bundle in "$study"/raw/*.tar.gz; do
  name=$(basename "$bundle" .tar.gz)
  "$python" -B "$study/../benchmark-overhead/bundle.py" unpack "$bundle" "$work/$name"
done
"$python" -B "$study/analyze_faults.py" --all --verify "$work/fault-trace" "$study/attribution.json"
"$python" -B "$study/render.py" --host mac "$work/mac-host/timings" --host neo "$work/neo-host/timings" \
  --output "$work/results"
cmp "$study/aggregate.json" "$work/results/aggregate.json"
"$python" -B "$study/long-summary.py" --host mac "$work/mac-host/long" --host neo "$work/neo-host/long" \
  --headline "$work/results/aggregate.json" --output "$work/results/long-summary.json"
cmp "$study/long-summary.json" "$work/results/long-summary.json"
"$python" -B "$study/verify-startup.py" "$work/startup-mac" "$work/startup-neo" "$work/results/startup-summary.json"
cmp "$study/startup-summary.json" "$work/results/startup-summary.json"
for host in mac neo; do
  for test in progress storage attachment; do
    grep -Fq '[  PASSED  ]' "$work/$host-host/$test-tests.log"
  done
done
echo "Verified fault addresses, actor timings, both stream lengths, startup and correctness evidence"
