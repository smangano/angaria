#!/usr/bin/env bash
set -euo pipefail
head=$1
base=$2
work=$3
evidence=$4
host=$5
capture="$head/benchmarks/run_with_log.sh"
study="$head/benchmarks/results/milestone-9-serialization"
snapshot="$head/benchmarks/results/milestone-8-integration/run-integration.sh"
base_build="$work/base/release"
head_build="$work/head/release"
pin=$(git -C "$head" rev-parse HEAD)
mkdir -p "$evidence/logs"
common=(--commit "$pin" --host "$host")
if [[ $(uname -s) == Linux ]]; then common+=(--cpu 2); fi

cache_value()
{
  sed -n "s/^$1:[^=]*=//p" "$2/CMakeCache.txt"
}
for build in "$base_build" "$head_build"; do
  test "$(cache_value CMAKE_BUILD_TYPE "$build")" = Release
  test "$(cache_value ANGARIA_ENABLE_DIAGNOSTICS "$build")" = OFF
  test "$(cache_value ANGARIA_ENABLE_CACHEGRIND "$build")" = OFF
  for setting in CMAKE_CXX_COMPILER CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE; do
    test "$(cache_value "$setting" "$build")" = "$(cache_value "$setting" "$head_build")"
  done
done

measure()
{
  local group=$1; shift
  bash "$capture" "$evidence/logs/before-$group.log" bash "$snapshot" snapshot "$work"
  local status=0
  bash "$capture" "$evidence/logs/$group.log" "$@" || status=$?
  bash "$capture" "$evidence/logs/after-$group.log" bash "$snapshot" snapshot "$work"
  return "$status"
}

measure codec python3 -B "$study/codec-study.py" collect --baseline-source "$base" --candidate-source "$head" \
  --baseline "$base_build/angaria_compound_codec_cost" --candidate "$head_build/angaria_compound_codec_cost" \
  --output "$evidence/codec" "${common[@]}"
bash "$capture" "$evidence/logs/verify-codec.log" python3 -B "$study/codec-study.py" verify \
  "$evidence/codec" --commit "$pin" --output "$evidence/codec-summary.json"
measure serialization python3 -B "$study/serialization-study.py" collect --source "$head" \
  --candidate "$head_build/angaria_serialization_cost" --output "$evidence/serialization" "${common[@]}"
bash "$capture" "$evidence/logs/verify-serialization.log" python3 -B "$study/serialization-study.py" verify \
  "$evidence/serialization" --commit "$pin" --output "$evidence/serialization-summary.json"
