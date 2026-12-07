#!/usr/bin/env bash
set -euo pipefail

head=$1
transport_base=$2
transport_build=$3
codec_base=$4
codec_build=$5
work=$6
evidence=$7
host=$8
re2=$9

study="$head/benchmarks/results/milestone-9-final-qualification"
ordinary="$head/benchmarks/results/milestone-8-final-qualification/ordinary.py"
snapshot="$head/benchmarks/results/milestone-8-integration/run-integration.sh"
capture="$head/benchmarks/run_with_log.sh"
cmake=${ANGARIA_CMAKE:-cmake}
ctest=${ANGARIA_CTEST:-ctest}
pin=$(git -C "$head" rev-parse HEAD)
transport_pin=$(git -C "$transport_base" rev-parse HEAD)
release="$work/release"
logs="$evidence/logs"
mkdir -p "$logs" "$evidence/setup"

for source in "$head" "$transport_base" "$codec_base"; do
  test -z "$(git -C "$source" status --porcelain --untracked-files=no)"
done

build()
{
  local profile=$1
  local setup="$evidence/setup/$profile"
  local flags=(-DCMAKE_BUILD_TYPE=Release -DBoost_DIR="$ANGARIA_BOOST_DIR"
    -DFETCHCONTENT_SOURCE_DIR_CPPTOML="$ANGARIA_CPPTOML" -DFETCHCONTENT_SOURCE_DIR_ANGARIA_RE2="$re2")
  local targets
  if [[ "$profile" == strict ]]; then
    flags+=('-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror' -DBUILD_TESTING=ON -DANGARIA_ENABLE_DIAGNOSTICS=ON
      -DANGARIA_BUILD_IPC_COMPARISON=OFF -DGTest_DIR="$ANGARIA_GTEST_DIR")
    if [[ "$host" == MacStudio ]]; then flags+=(-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0); fi
    targets=(all)
  else
    flags+=(-DBUILD_TESTING=OFF -DANGARIA_ENABLE_DIAGNOSTICS=OFF -DANGARIA_BUILD_IPC_COMPARISON=ON
      -DFETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG="$ANGARIA_NANOMSG")
    targets=(angaria_ipc_comparison angaria_loss_comparison angaria_compound_codec_cost
      angaria_text_pool_cost angaria_serialization_cost)
  fi
  mkdir "$setup"
  bash "$capture" "$setup/configure.log" "$cmake" -S "$head" -B "$work/$profile" "${flags[@]}"
  cp "$work/$profile/CMakeCache.txt" "$setup/"
  bash "$capture" "$setup/build.log" "$cmake" --build "$work/$profile" \
    --parallel "${ANGARIA_BUILD_JOBS:-10}" --target "${targets[@]}"
}

build strict &
strict_pid=$!
build release &
release_pid=$!
build_status=0
wait "$strict_pid" || build_status=1
wait "$release_pid" || build_status=1
test "$build_status" = 0
bash "$capture" "$evidence/setup/strict/ctest.log" "$ctest" --test-dir "$work/strict" --output-on-failure \
  --output-junit "$evidence/setup/strict/ctest.xml"

cache_value()
{
  sed -n "s/^$1:[^=]*=//p" "$2/CMakeCache.txt"
}
for directory in "$transport_build" "$codec_build" "$release"; do
  test "$(cache_value CMAKE_BUILD_TYPE "$directory")" = Release
  test "$(cache_value ANGARIA_ENABLE_DIAGNOSTICS "$directory")" = OFF
  test "$(cache_value ANGARIA_ENABLE_CACHEGRIND "$directory")" = OFF
  for key in CMAKE_CXX_COMPILER CMAKE_CXX_FLAGS CMAKE_CXX_FLAGS_RELEASE; do
    test "$(cache_value "$key" "$directory")" = "$(cache_value "$key" "$release")"
  done
done

fixed_affinity=()
mixed_affinity=()
local_affinity=()
if [[ "$host" == Neo ]]; then
  fixed_affinity=(taskset -c 2,3)
  mixed_affinity=(--cpus 2 3)
  local_affinity=(--cpu 2)
fi

measure()
{
  local lane=$1
  shift
  bash "$capture" "$logs/before-$lane.log" bash "$snapshot" snapshot "$work"
  local status=0
  bash "$capture" "$logs/$lane.log" "$@" || status=$?
  bash "$capture" "$logs/after-$lane.log" bash "$snapshot" snapshot "$work"
  return "$status"
}

measure fixed "${fixed_affinity[@]}" python3 -B "$ordinary" --head-root "$head" collect \
  --base-root "$transport_base" --base-executable "$transport_build/angaria_ipc_comparison" --base-commit "$transport_pin" \
  --head-executable "$release/angaria_ipc_comparison" --head-commit "$pin" --host-label "$host" --output "$evidence/fixed"
bash "$capture" "$logs/verify-fixed.log" python3 -B "$ordinary" --head-root "$head" verify "$evidence/fixed"

measure mixed python3 -B "$study/study.py" mixed collect --baseline-source "$transport_base" --candidate-source "$head" \
  --baseline "$transport_build/angaria_loss_comparison" --candidate "$release/angaria_loss_comparison" \
  --host "$host" --output "$evidence/mixed" "${mixed_affinity[@]}"
measure codec python3 -B "$study/study.py" codec collect --baseline-source "$codec_base" --candidate-source "$head" \
  --baseline "$codec_build/angaria_compound_codec_cost" --candidate "$release/angaria_compound_codec_cost" \
  --host "$host" --commit "$pin" --output "$evidence/codec" "${local_affinity[@]}"
measure pool python3 -B "$study/study.py" pool collect --candidate-source "$head" --candidate "$release/angaria_text_pool_cost" \
  --host "$host" --commit "$pin" --output "$evidence/pool" "${local_affinity[@]}"
measure serialization python3 -B "$study/study.py" serialization collect --source "$head" \
  --candidate "$release/angaria_serialization_cost" --host "$host" --commit "$pin" \
  --output "$evidence/serialization" "${local_affinity[@]}"

for lane in mixed codec pool serialization; do
  bash "$capture" "$logs/verify-$lane.log" python3 -B "$study/study.py" "$lane" verify "$evidence/$lane" \
    --commit "$pin" --output "$evidence/$lane-summary.json"
done
