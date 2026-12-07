#!/usr/bin/env bash
set -euo pipefail

root=$(cd "$1" && pwd -P)
study="$root/benchmarks/results/milestone-9-integration"
raw="$study/raw"
ordinary="$root/benchmarks/results/milestone-8-final-qualification/ordinary.py"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

for host in mac neo; do
  evidence="$raw/$host"
  python3 -B "$ordinary" --head-root "$root" verify "$evidence/fixed"
  cmp "$evidence/fixed/summary.json" "$study/summaries/$host-fixed.json"
  python3 -B "$raw/reproduction/mixed.py" verify "$evidence/mixed" \
    --baseline-commit "$(cat "$evidence/setup/base.commit")" \
    --candidate-commit "$(cat "$evidence/setup/head.commit")" \
    --output "$scratch/$host-mixed.json"
  cmp "$scratch/$host-mixed.json" "$study/summaries/$host-mixed.json"
done

python3 -B "$ordinary" --head-root "$root" verify "$raw/mac/fixed-repeat"
cmp "$raw/mac/fixed-repeat/summary.json" "$study/summaries/mac-fixed-repeat.json"
python3 -B "$raw/reproduction/mac-aa.py" "$root" verify "$raw/mac/same-binary"
python3 -B "$raw/reproduction/mac-aa.py" "$root" summarize "$raw/mac/same-binary" "$scratch/mac-same-binary.json"
cmp "$scratch/mac-same-binary.json" "$study/summaries/mac-same-binary.json"

python3 -B "$study/plot_integration.py" "$raw/mac/fixed/summary.json" "$raw/neo/fixed/summary.json" \
  "$scratch/integration-comparison.svg"
cmp "$scratch/integration-comparison.svg" "$study/integration-comparison.svg"
