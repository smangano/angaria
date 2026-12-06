#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 || ! $2 =~ ^[a-z][a-z0-9-]*$ ]]; then
  printf 'Usage: %s WORK PHASE\n' "$0" >&2
  exit 2
fi

work=$(cd "$1" && pwd -P)
phase=$2
source="$work/source"
study="$source/benchmarks/results/milestone-8-final-qualification"
tool=/tmp/angaria-neo-perf.SaGRwa/deps/usr
dependencies=/tmp/angaria-neo-integration.fq7uot
cmake_packages="$dependencies/deps/usr/lib/aarch64-linux-gnu/cmake"

export LD_LIBRARY_PATH="$tool/lib/aarch64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
export ANGARIA_CMAKE="$tool/bin/cmake"
export ANGARIA_CTEST="$tool/bin/ctest"
export ANGARIA_BOOST_DIR="$cmake_packages/Boost-1.74.0"
export ANGARIA_GTEST_DIR="$cmake_packages/GTest"
export ANGARIA_CPPTOML="$dependencies/candidate-diagnostic/_deps/cpptoml-src"
export ANGARIA_NANOMSG="$dependencies/candidate-release/_deps/angaria_nanomsg-src"
export ANGARIA_TIMING_CPUS=2-5
export ANGARIA_BUILD_JOBS=13

mkdir -p "$work/evidence/logs"
launch=$(mktemp -d "$work/evidence/logs/neo-$phase.XXXXXX")
exec bash "$source/benchmarks/run_with_log.sh" "$launch/launch.log" \
  bash "${ANGARIA_RUN_HOST:-$study/run-host.sh}" "$phase" "$source" "$work/m6-source" "$work/build" "$work/evidence" Neo
