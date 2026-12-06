#!/usr/bin/env bash
set -euo pipefail

phase=$1
source=$2
base=$3
work=$4
evidence=$5
label=$6
study="$source/benchmarks/results/milestone-8-final-qualification"
capture="$source/benchmarks/run_with_log.sh"
cmake=${ANGARIA_CMAKE:-cmake}
ctest=${ANGARIA_CTEST:-ctest}
jobs=${ANGARIA_BUILD_JOBS:-8}
strict="$work/strict"
release="$work/release"
baseline="$work/m6-release"
mkdir -p "$evidence/setup" "$evidence/logs"

host_snapshot()
{
  local work=$1
  date -u
  uname -sm
  uptime
  df -h "$work" /tmp
  if [[ "$(uname -s)" == Darwin ]]; then
    pmset -g therm
    top -l 4 -s 2 -o cpu -n 13 -stats pid,command,cpu,time,threads,mem
  else
    LC_ALL=C vmstat 1 4
    ps -Ao pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,15p'
    LC_ALL=C lscpu
    df -h /dev/shm
  fi
}
export -f host_snapshot

build()
{
  local mode=$1 code=$2 directory=$3 build_tests=$4 diagnostics=$5 compare=$6
  shift 6
  local setup="$evidence/setup/$mode"
  mkdir "$setup"
  bash "$capture" "$setup/configure.log" "$cmake" -S "$code" -B "$directory" \
    -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING="$build_tests" \
    -DANGARIA_ENABLE_DIAGNOSTICS="$diagnostics" -DANGARIA_BUILD_IPC_COMPARISON="$compare" \
    -DBoost_DIR="$ANGARIA_BOOST_DIR" -DGTest_DIR="$ANGARIA_GTEST_DIR" \
    -DFETCHCONTENT_SOURCE_DIR_CPPTOML="$ANGARIA_CPPTOML" \
    -DFETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG="$ANGARIA_NANOMSG" "$@"
  cp "$directory/CMakeCache.txt" "$setup/"
  if [[ "$mode" == m6 ]]; then
    bash "$capture" "$setup/build.log" "$cmake" --build "$directory" --parallel "$jobs" \
      --target angaria_ipc_comparison
  elif [[ "$mode" == release ]]; then
    bash "$capture" "$setup/build.log" "$cmake" --build "$directory" --parallel "$jobs" \
      --target angaria_ipc_comparison angaria_m8_composed_qualification
  else
    bash "$capture" "$setup/build.log" "$cmake" --build "$directory" --parallel "$jobs"
  fi
}

case "$phase" in
  baseline)
    git -C "$base" rev-parse HEAD > "$evidence/setup/m6.commit"
    build m6 "$base" "$baseline" OFF OFF ON
    ;;
  strict)
    build strict "$source" "$strict" ON ON OFF '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
    bash "$capture" "$evidence/setup/strict/ctest.log" "$ctest" --test-dir "$strict" \
      --output-on-failure --output-junit "$evidence/setup/strict/ctest.xml"
    bash "$capture" "$evidence/setup/strict/disk-full.log" \
      bash "$study/run-volume.sh" "$strict/angaria_tests"
    ;;
  release)
    git -C "$source" rev-parse HEAD > "$evidence/setup/m8.commit"
    git -C "$source" status --porcelain --untracked-files=no > "$evidence/setup/m8-worktree.txt"
    test ! -s "$evidence/setup/m8-worktree.txt"
    build release "$source" "$release" OFF OFF ON
    ;;
  time|time-composed)
    if [[ -n "${ANGARIA_TIMING_CPUS:-}" ]]; then
      test "$(uname -s)" == Linux
      printf '%s\n' "$ANGARIA_TIMING_CPUS" > "$evidence/setup/timing-cpus.txt"
      timing=(taskset -c "$ANGARIA_TIMING_CPUS")
    else
      timing=(env)
    fi
    bash "$capture" "$evidence/logs/$phase-before.log" host_snapshot "$work"
    if [[ "$phase" == time ]]; then
      bash "$capture" "$evidence/logs/ordinary.log" "${timing[@]}" python3 -B "$study/ordinary.py" \
        --head-root "$source" collect --base-root "$base" \
        --base-executable "$baseline/angaria_ipc_comparison" --base-commit "$(cat "$evidence/setup/m6.commit")" \
        --head-executable "$release/angaria_ipc_comparison" --head-commit "$(cat "$evidence/setup/m8.commit")" \
        --host-label "$label" --output "$evidence/ordinary"
    fi
    bash "$capture" "$evidence/logs/$phase-after-ordinary.log" host_snapshot "$work"
    mkdir "$evidence/composed"
    printf '%s\n' control pressure pressure control control pressure pressure control \
      control pressure pressure control > "$evidence/composed/plan.txt"
    if [[ "$(uname -s)" == Darwin ]]; then
      shasum -a 256 "$release/angaria_m8_composed_qualification" > "$evidence/composed/executable.SHA256"
    else
      sha256sum "$release/angaria_m8_composed_qualification" > "$evidence/composed/executable.SHA256"
    fi
    attempt=0
    while read -r lane; do
      attempt=$((attempt + 1))
      tag=$(printf '%02d-%s' "$attempt" "$lane")
      bash "$capture" "$evidence/composed/$tag.log" "${timing[@]}" \
        "$release/angaria_m8_composed_qualification" "$lane" "$evidence/composed/$tag" 4096
    done < "$evidence/composed/plan.txt"
    bash "$capture" "$evidence/logs/$phase-after-composed.log" host_snapshot "$work"
    ;;
  *) exit 2 ;;
esac
