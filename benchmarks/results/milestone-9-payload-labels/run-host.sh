#!/usr/bin/env bash
set -euo pipefail

phase=$1
source=$2
work=$3
evidence=$4
study="$source/benchmarks/results/milestone-9-payload-labels"
capture="$source/benchmarks/run_with_log.sh"
cmake=${ANGARIA_CMAKE:-cmake}
ctest=${ANGARIA_CTEST:-ctest}
mkdir -p "$evidence/setup" "$evidence/logs"

case "$phase" in
  strict|release)
    setup="$evidence/setup/$phase"
    mkdir "$setup"
    common=(-DCMAKE_BUILD_TYPE=Release
      -DBoost_DIR="$ANGARIA_BOOST_DIR" -DFETCHCONTENT_SOURCE_DIR_CPPTOML="$ANGARIA_CPPTOML")
    if [[ "$phase" == strict ]]; then
      common+=('-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
        -DANGARIA_ENABLE_DIAGNOSTICS=ON -DBUILD_TESTING=ON -DANGARIA_BUILD_IPC_COMPARISON=OFF
        -DGTest_DIR="$ANGARIA_GTEST_DIR")
      target=all
    else
      # Match the existing uninstrumented 0.8.7 comparison build.
      common+=(-DANGARIA_ENABLE_DIAGNOSTICS=OFF -DBUILD_TESTING=OFF -DANGARIA_BUILD_IPC_COMPARISON=ON
        -DFETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG="$ANGARIA_NANOMSG")
      target=angaria_loss_comparison
    fi
    bash "$capture" "$setup/configure.log" "$cmake" -S "$source" -B "$work/$phase" "${common[@]}"
    cp "$work/$phase/CMakeCache.txt" "$setup/"
    bash "$capture" "$setup/build.log" "$cmake" --build "$work/$phase" \
      --parallel "${ANGARIA_BUILD_JOBS:-8}" --target "$target"
    if [[ "$phase" == strict ]]; then
      bash "$capture" "$setup/ctest.log" "$ctest" --test-dir "$work/strict" \
        --output-on-failure --output-junit "$setup/ctest.xml"
    fi
    ;;
  time)
    baseline_source=$5
    baseline_executable=$6
    label=$7
    snapshot="$source/benchmarks/results/milestone-8-integration/run-integration.sh"
    benchmark=(python3 -B "$study/study.py" collect --candidate-source "$source"
      --candidate "$work/release/angaria_loss_comparison" --baseline-source "$baseline_source"
      --baseline "$baseline_executable" --host "$label" --output "$evidence/timing")
    if [[ "$(uname -s)" == Linux ]]; then
      benchmark+=(--cpus 2 3)
    fi
    bash "$capture" "$evidence/logs/before-timing.log" bash "$snapshot" snapshot "$work"
    bash "$capture" "$evidence/logs/timing.log" "${benchmark[@]}"
    bash "$capture" "$evidence/logs/after-timing.log" bash "$snapshot" snapshot "$work"
    ;;
  *) exit 2 ;;
esac
