#!/usr/bin/env bash
# Reconstruct the published figures from the restored attempts.
set -euo pipefail

root=$(cd "$1" && pwd -P)
study="$root/benchmarks/results/milestone-9-transport"
qualification="$root/benchmarks/results/milestone-8-final-qualification"
raw="$study/raw"
neo="$raw/neo"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

ordinary()
{
  local collection=$1
  local summary=$2
  python3 -B "$qualification/ordinary.py" --head-root "$root" verify "$collection"
  cmp "$collection/summary.json" "$study/summaries/$summary.json"
}

python3 -B "$qualification/neo_followup.py" --head-root "$root" verify "$neo/history"
cmp "$neo/history/summary.json" "$study/summaries/neo-history.json"
python3 -B "$qualification/neo_tail_analysis.py" "$neo/history" \
  --profile public-send-recorded --profile public-send-acknowledged --output "$scratch/tails.json"
cmp "$scratch/tails.json" "$study/summaries/neo-history-tails.json"
python3 -B "$study/plot_history.py" "$neo/history/summary.json" "$scratch/tails.json" "$scratch/neo-history.svg"
cmp "$scratch/neo-history.svg" "$study/neo-history.svg"

python3 -B "$raw/reproduction/credit-sweep.py" "$root" verify "$neo/credit"
python3 -B "$raw/reproduction/credit-sweep.py" "$root" summarize "$neo/credit" "$scratch/credit.json"
cmp "$scratch/credit.json" "$study/summaries/neo-credit.json"
python3 -B "$study/check_perf.py" "$root" "$neo/perf-final" \
  "$raw/reproduction/profile-neo.py" "$study/summaries/neo-perf.json"

for host in mac neo; do
  for name in direct-preflight source-operation inline-word; do
    ordinary "$raw/$host/variants/$name/fixed" "$host-$name"
  done
  ordinary "$raw/$host/confirmation/fixed" "$host-source-confirm-fixed"
  python3 -B "$raw/reproduction/mixed.py" verify "$raw/$host/confirmation/mixed" \
    --baseline-commit 137dba6d19581914d68a393be6e0cfe843733966 \
    --candidate-commit 49ac76fa9b57fe9acc6f6c09a2254279e747b6c7 \
    --output "$scratch/$host-mixed.json"
  cmp "$scratch/$host-mixed.json" "$study/summaries/$host-source-confirm-mixed.json"
done

python3 -B "$study/plot_source_operation.py" "$neo/variants/source-operation/fixed/summary.json" \
  "$neo/confirmation/fixed/summary.json" "$scratch/neo-mixed.json" "$scratch/neo-source-operation.svg"
cmp "$scratch/neo-source-operation.svg" "$study/neo-source-operation.svg"

for boundary in 8-2-to-8-3 8-3-to-8-4 8-4-to-8-5; do
  ordinary "$neo/boundary/$boundary" "$boundary"
done
