#!/usr/bin/env bash
# Both arms reuse the same source tree, CMake cache, library and link command.
set -euo pipefail
action=$1
work=$2
study=$3
jobs=$4
src="$work/source"
build="$work/build"
capture="$src/benchmarks/run_with_log.sh"
case "$action" in
prepare)
  archive=$5
  cache=$6
  mkdir "$work"
  mkdir "$work/logs" "$src"
  tar -xf "$archive" -C "$src"
  get() { sed -n "s/^$1:[^=]*=//p" "$cache"; }
  cmake=$(get CMAKE_COMMAND)
  printf '%s\n' "$cmake" > "$work/cmake-path"
  args=(-DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
        -DBUILD_TESTING=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF -DANGARIA_BUILD_IPC_COMPARISON=ON)
  for name in Boost_DIR GTest_DIR FETCHCONTENT_SOURCE_DIR_CPPTOML FETCHCONTENT_SOURCE_DIR_ANGARIA_RE2 FETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG; do
    v=$(get "$name")
    if [[ -n "$v" ]]; then args+=("-D$name=$v"); fi
  done
  bash "$capture" "$work/logs/configure.log" "$cmake" -S "$src" -B "$build" "${args[@]}"
  bash "$capture" "$work/logs/stock-build.log" "$cmake" --build "$build" --parallel "$jobs" --target angaria_loss_comparison
  ;;
baseline|candidate)
  dest="$work/$action"
  mkdir "$dest" "$dest/CMakeFiles"
  if [[ "$action" == candidate ]]; then
    (cd "$src" && patch -p1 < "$study/native-width-progress.patch") > "$work/logs/apply.log" 2>&1
    bash "$capture" "$work/logs/candidate-build.log" "$(cat "$work/cmake-path")" --build "$build" \
      --parallel "$jobs" --target angaria_loss_comparison
  fi
  cp "$build/angaria_loss_comparison" "$build/VERSION" "$build/CMakeCache.txt" "$src/src/recorded_progress.cpp" "$dest/"
  for target in angaria angaria_loss_comparison; do
    rel="CMakeFiles/$target.dir"
    mkdir "$dest/$rel"
    cp "$build/$rel/flags.make" "$build/$rel/link.txt" "$dest/$rel/"
  done
  bash "$capture" "$work/logs/ops-build-$action.log" python3 -B "$study/ops.py" build "$build" "$dest/angaria_progress_ops"
  ;;
*) echo "Choose prepare, baseline or candidate" >&2; exit 2 ;;
esac
