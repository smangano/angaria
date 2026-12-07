#!/usr/bin/env bash
set -euo pipefail

phase=$1
head=$2
base=$3
head_build=$4
base_build=$5
evidence=$6
host=$7
driver="$head/benchmarks/compound_codec_cost.cpp"
study="$head/benchmarks/results/milestone-9-compound-fields/codec-study.py"
capture="$head/benchmarks/run_with_log.sh"
snapshot="$head/benchmarks/results/milestone-8-integration/run-integration.sh"
mkdir -p "$evidence/logs"

cache_value()
{
  sed -n "s/^$1:[^=]*=//p" "$2/CMakeCache.txt"
}

case "$phase" in
  build)
    mkdir "$evidence/setup" "$evidence/drivers"
    head_cxx=$(cache_value CMAKE_CXX_COMPILER "$head_build")
    base_cxx=$(cache_value CMAKE_CXX_COMPILER "$base_build")
    test -n "$head_cxx"
    test "$head_cxx" = "$base_cxx"
    for item in "$head_build" "$base_build"; do
      test "$(cache_value CMAKE_BUILD_TYPE "$item")" = Release
      test "$(cache_value ANGARIA_ENABLE_DIAGNOSTICS "$item")" = OFF
      test "$(cache_value ANGARIA_ENABLE_CACHEGRIND "$item")" = OFF
      test "$(cache_value CMAKE_CXX_FLAGS "$item")" = "$(cache_value CMAKE_CXX_FLAGS "$head_build")"
      test "$(cache_value CMAKE_CXX_FLAGS_RELEASE "$item")" = "$(cache_value CMAKE_CXX_FLAGS_RELEASE "$head_build")"
    done
    cp "$head_build/CMakeCache.txt" "$evidence/setup/candidate.CMakeCache.txt"
    cp "$base_build/CMakeCache.txt" "$evidence/setup/baseline.CMakeCache.txt"
    bash "$capture" "$evidence/setup/compiler.log" "$head_cxx" --version
    flags=(-std=c++20 -O3 -DNDEBUG -Wall -Wextra -Werror -pthread)
    bash "$capture" "$evidence/setup/baseline-driver.log" "$base_cxx" "${flags[@]}" \
      -DANGARIA_COMPOUND_CODEC_BASELINE -I"$base/include" -I"$base_build/generated" \
      "$driver" "$base_build/libangaria.a" -o "$evidence/drivers/baseline"
    bash "$capture" "$evidence/setup/candidate-driver.log" "$head_cxx" "${flags[@]}" \
      -I"$head/include" -I"$head_build/generated" \
      "$driver" "$head_build/libangaria.a" -o "$evidence/drivers/candidate"
    ;;
  time)
    commit=$(git -C "$head" rev-parse HEAD)
    args=(collect --candidate-source "$head" --baseline-source "$base" --commit "$commit"
      --candidate "$evidence/drivers/candidate" --baseline "$evidence/drivers/baseline"
      --host "$host" --output "$evidence/timing")
    if [[ "$(uname -s)" == Linux ]]; then
      args+=(--cpu "${ANGARIA_CODEC_CPU:-2}")
    fi
    bash "$capture" "$evidence/logs/before-codec.log" bash "$snapshot" snapshot "$evidence"
    status=0
    bash "$capture" "$evidence/logs/codec.log" python3 -B "$study" "${args[@]}" || status=$?
    bash "$capture" "$evidence/logs/after-codec.log" bash "$snapshot" snapshot "$evidence"
    if [[ "$status" != 0 ]]; then
      exit "$status"
    fi
    bash "$capture" "$evidence/logs/verify.log" python3 -B "$study" verify "$evidence/timing" \
      --commit "$commit" --output "$evidence/summary.json"
    ;;
  *) exit 2 ;;
esac
