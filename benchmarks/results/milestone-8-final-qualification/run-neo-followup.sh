#!/usr/bin/env bash
set -euo pipefail

primary=$1
work=$2
study="$primary/source/benchmarks/results/milestone-8-final-qualification"
capture="$primary/source/benchmarks/run_with_log.sh"
tool=/tmp/angaria-neo-perf.SaGRwa/deps/usr
dependencies=/tmp/angaria-neo-integration.fq7uot
export LD_LIBRARY_PATH="$tool/lib/aarch64-linux-gnu${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
evidence="$work/evidence"
mkdir -p "$evidence/setup"
cd "$work"
bash "$capture" "$evidence/setup/source-check.log" sha256sum -c M7-SOURCE.SHA256
tar -xzf m7-source.tar.gz
test "$(git -C m7-source rev-parse HEAD)" = "$(cat m7.commit)"
cp m7.commit M7-SOURCE.SHA256 "$evidence/setup/"
test "$(git -C "$primary/source" rev-parse HEAD)" = "$(cat "$primary/candidate.commit")"
test "$(git -C "$primary/m6-source" rev-parse HEAD)" = 055c4ea7602281168ba25919fc3afa70729aff90
bash "$capture" "$evidence/setup/m7-configure.log" "$tool/bin/cmake" -S "$work/m7-source" -B "$work/m7-release" \
  -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=OFF \
  -DANGARIA_ENABLE_DIAGNOSTICS=OFF -DANGARIA_BUILD_IPC_COMPARISON=ON \
  -DBoost_DIR="$dependencies/deps/usr/lib/aarch64-linux-gnu/cmake/Boost-1.74.0" \
  -DFETCHCONTENT_SOURCE_DIR_CPPTOML="$dependencies/candidate-diagnostic/_deps/cpptoml-src" \
  -DFETCHCONTENT_SOURCE_DIR_ANGARIA_NANOMSG="$dependencies/candidate-release/_deps/angaria_nanomsg-src"
bash "$capture" "$evidence/setup/m7-build.log" "$tool/bin/cmake" --build "$work/m7-release" \
  --parallel 13 --target angaria_ipc_comparison
cp "$work/m7-release/CMakeCache.txt" "$evidence/setup/m7-CMakeCache.txt"
for reference in m6 m7; do
  if [[ "$reference" == m6 ]]; then
    base_source="$primary/m6-source"
    base_build="$primary/build/m6-release"
  else
    base_source="$work/m7-source"
    base_build="$work/m7-release"
  fi
  bash "$capture" "$evidence/setup/$reference-load.log" vmstat 1 4
  bash "$capture" "$evidence/$reference.log" \
    taskset -c 2-5 python3 -B "$work/neo_followup.py" --head-root "$primary/source" collect \
    --base-root "$base_source" --base-executable "$base_build/angaria_ipc_comparison" \
    --base-commit "$(git -C "$base_source" rev-parse HEAD)" \
    --head-executable "$primary/build/release/angaria_ipc_comparison" --head-commit "$(cat "$primary/candidate.commit")" \
    --output "$evidence/$reference" --host-label Neo
  bash "$capture" "$evidence/$reference-verify.log" python3 -B "$work/neo_followup.py" \
    --head-root "$primary/source" verify "$evidence/$reference"
done
