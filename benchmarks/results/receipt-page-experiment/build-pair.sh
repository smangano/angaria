#!/usr/bin/env bash
# Use a fresh directory and a source archive of the revision named in the study.
set -euo pipefail
workspace=$1
archive=$2
patch_file=$3
cache=$4
parallel=$5
mkdir "$workspace"
src="$workspace/source"
build="$workspace/build"
mkdir "$src" "$workspace/logs"
tar -xf "$archive" -C "$src"
capture="$src/benchmarks/run_with_log.sh"
get() { sed -n "s/^$1:[^=]*=//p" "$cache"; }
cmake=$(get CMAKE_COMMAND)
args=(-DCMAKE_BUILD_TYPE=Release '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
      -DBUILD_TESTING=ON -DANGARIA_BUILD_IPC_COMPARISON=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF)
for name in Boost_DIR GTest_DIR FETCHCONTENT_SOURCE_DIR_CPPTOML FETCHCONTENT_SOURCE_DIR_ANGARIA_RE2 FETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG; do
  value=$(get "$name")
  if test -n "$value"; then args+=("-D$name=$value"); fi
done
bash "$capture" "$workspace/logs/configure.log" "$cmake" -S "$src" -B "$build" "${args[@]}"
for lane in baseline candidate; do
  if [[ "$lane" == candidate ]]; then
    (cd "$src" && patch -p1 < "$patch_file") > "$workspace/logs/apply.log" 2>&1
  fi
  bash "$capture" "$workspace/logs/$lane-build.log" "$cmake" --build "$build" \
    --parallel "$parallel" --target angaria_loss_comparison
  dest="$workspace/$lane"
  mkdir "$dest" "$dest/CMakeFiles"
  cp "$build/angaria_loss_comparison" "$build/VERSION" "$build/CMakeCache.txt" "$dest/"
  cp "$src/src/recorded_progress.cpp" "$dest/"
  for target in angaria angaria_loss_comparison; do
    rel="CMakeFiles/$target.dir"
    mkdir "$dest/$rel"
    cp "$build/$rel/flags.make" "$build/$rel/link.txt" "$dest/$rel/"
  done
done
