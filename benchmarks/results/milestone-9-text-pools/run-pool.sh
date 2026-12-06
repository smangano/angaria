#!/usr/bin/env bash
set -euo pipefail

head=$1
head_build=$2
evidence=$3
host=$4
study="$head/benchmarks/results/milestone-9-text-pools/pool-study.py"
capture="$head/benchmarks/run_with_log.sh"
snapshot="$head/benchmarks/results/milestone-8-integration/run-integration.sh"
commit=$(git -C "$head" rev-parse HEAD)
mkdir -p "$evidence/logs"

cache_value()
{
  sed -n "s/^$1:[^=]*=//p" "$head_build/CMakeCache.txt"
}

test "$(cache_value CMAKE_BUILD_TYPE)" = Release
test "$(cache_value ANGARIA_ENABLE_DIAGNOSTICS)" = OFF
test "$(cache_value ANGARIA_ENABLE_CACHEGRIND)" = OFF
args=(collect --candidate-source "$head" --candidate "$head_build/angaria_text_pool_cost"
  --commit "$commit" --host "$host" --output "$evidence/timing")
if [[ "$(uname -s)" == Linux ]]; then
  args+=(--cpu "${ANGARIA_CODEC_CPU:-2}")
fi

bash "$capture" "$evidence/logs/before-pool.log" bash "$snapshot" snapshot "$evidence"
status=0
bash "$capture" "$evidence/logs/pool.log" python3 -B "$study" "${args[@]}" || status=$?
bash "$capture" "$evidence/logs/after-pool.log" bash "$snapshot" snapshot "$evidence"
if [[ "$status" != 0 ]]; then
  exit "$status"
fi
bash "$capture" "$evidence/logs/verify.log" python3 -B "$study" verify "$evidence/timing" \
  --commit "$commit" --output "$evidence/summary.json"
