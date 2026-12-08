#!/usr/bin/env bash
# Freeze matched release workers, collect timings, then run diagnostics.
set -euo pipefail
out=$1
build=$2
root=$(git rev-parse --show-toplevel)
study="$root/benchmarks/results/source-empty-cut"
cap="$root/benchmarks/run_with_log.sh"
base=9f3e8f0714e4933f99ccc2c9f181296825b08f5a
test "$(uname -m)" = x86_64
mkdir -p "$out/host" "$out/bin" "$out/provenance" "$build/source"
git rev-parse HEAD > "$out/provenance/workflow.commit"
printf '%s\n' "$base" > "$out/provenance/base.commit"
printf '%s/%s\n' "$GITHUB_RUN_ID" "$GITHUB_RUN_ATTEMPT" > "$out/provenance/run.txt"
cp "$study"/{candidate.patch,candidate-sources.sha256,collect.py,reconstruct.py,x86.py,run-x86.sh} "$out/provenance/"
cp "$root/.github/workflows/source-empty-cut-x86.yml" "$out/provenance/"
uname -a > "$out/host/uname.log"
c++ --version > "$out/host/compiler.log"
cmake --version > "$out/host/cmake.log"
lscpu > "$out/host/lscpu.log"
lscpu -p=CPU,CORE,SOCKET,NODE > "$out/host/topology.csv"
python3 -B "$study/x86.py" placement "$out/host"
snapshot() {
  date -u
  uptime
  free -h
  df -h "$out" /tmp
  vmstat 1 2
  ps -eo pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,16p'
}
git archive "$base" -- . ':(exclude)benchmarks/results/**' | tar -x -C "$build/source"
(cd "$build/source" && sha256sum src/recorded_queue.cpp src/performance_diagnostics.h test/test_public_runtime_performance.cpp) \
  > "$out/provenance/stock-sources.sha256"
bash "$cap" "$out/config-release.log" cmake -S "$build/source" -B "$build/release" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANGARIA_BUILD_IPC_COMPARISON=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF -DBUILD_TESTING=OFF '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
snapshot > "$out/host/pre-build.log" 2>&1
bash "$cap" "$out/build-stock.log" cmake --build "$build/release" --parallel 4 --target angaria_source_selection_comparison
cp "$build/release/angaria_source_selection_comparison" "$out/bin/source-stock"
# Ensure the transferred source timestamp cannot leave the stock object cached.
sleep 1
bash "$cap" "$out/apply.log" git -C "$build/source" apply "$study/candidate.patch"
(cd "$build/source" && sha256sum -c "$study/candidate-sources.sha256") > "$out/provenance/source-validation.log" 2>&1
bash "$cap" "$out/build-candidate.log" cmake --build "$build/release" --parallel 4 --target angaria_source_selection_comparison
cp "$build/release/angaria_source_selection_comparison" "$out/bin/source-candidate"
if cmp -s "$out/bin/source-stock" "$out/bin/source-candidate"; then
  printf '%s\n' 'Candidate executable is identical to stock' >&2
  exit 1
fi
cp "$build/release/CMakeCache.txt" "$out/provenance/release-cache.txt"
(cd "$out" && sha256sum bin/source-stock bin/source-candidate) > "$out/provenance/binaries.sha256"
for cohort in smoke formal control; do
  snapshot > "$out/host/pre-$cohort.log" 2>&1
  binary="$out/bin/source-candidate"
  if [[ "$cohort" = control ]]; then binary="$out/bin/source-stock"; fi
  bash "$cap" "$out/$cohort.log" python3 -B "$study/x86.py" collect "$out/host" \
    "$out/$cohort" "$out/bin/source-stock" "$binary" --cohort "$cohort"
done
snapshot > "$out/host/post-timing.log" 2>&1
bash "$cap" "$out/config-tests.log" cmake -S "$build/source" -B "$build/diagnostic" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANGARIA_BUILD_IPC_COMPARISON=OFF -DANGARIA_ENABLE_DIAGNOSTICS=ON -DBUILD_TESTING=ON '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
bash "$cap" "$out/build-tests.log" cmake --build "$build/diagnostic" --parallel 4 --target \
  angaria_tests angaria_public_runtime_tests angaria_public_runtime_performance angaria_recorded_admission_tests
pattern='(^|/)(ProducerRouteTest|ProducerLogTest|ProducerLogSegmentation|Recorded|PublicMultiSource|PublicSource|PublicEventFd|PublicPublishing|PublicAllowedLoss|public_runtime_performance)'
bash "$cap" "$out/tests.log" ctest --test-dir "$build/diagnostic" -j 2 --output-on-failure -R "$pattern" --output-junit "$out/tests.xml"
cp "$build/diagnostic/Testing/Temporary/LastTest.log" "$out/LastTest.log"
