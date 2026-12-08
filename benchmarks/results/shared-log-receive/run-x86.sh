#!/usr/bin/env bash
# Build matched stock/candidate workers, collect native timings, then run diagnostics.
set -euo pipefail
out=$1
build=$2
root=$(git rev-parse --show-toplevel)
study="$root/benchmarks/results/shared-log-receive"
base=4416ed07f305c8f2f1319df1d105f6a583f10c52
test "$(uname -m)" = x86_64
mkdir -p "$out/host" "$out/bin" "$out/provenance" "$build/source"
git rev-parse HEAD > "$out/provenance/workflow.commit"
printf '%s\n' "$base" > "$out/provenance/base.commit"
printf '%s/%s\n' "$GITHUB_RUN_ID" "$GITHUB_RUN_ATTEMPT" > "$out/provenance/run.txt"
cp "$study"/{cached-direct-route.patch,collect.py,reconstruct.py,x86.py,run-x86.sh} "$out/provenance/"
cp "$root/.github/workflows/shared-log-x86.yml" "$out/provenance/"
uname -a > "$out/host/uname.log"
c++ --version > "$out/host/compiler.log"
cmake --version > "$out/host/cmake.log"
lscpu > "$out/host/lscpu.log"
lscpu -p=CPU,CORE,SOCKET,NODE > "$out/host/topology.csv"
python3 - "$out/host" <<'PY'
from itertools import permutations
import json, os, sys
from pathlib import Path
p = Path(sys.argv[1])
allowed = sorted(os.sched_getaffinity(0))
rows = {
    row[0]: tuple(row[1:3])
    for line in (p / "topology.csv").read_text().splitlines()
    if not line.startswith("#")
    for row in [tuple(map(int, line.split(",")[:3]))]
    if row[0] in allowed
}
eligible = [
    (producer, consumer, second)
    for producer, consumer, second in permutations(sorted(rows), 3)
    if rows[consumer] not in (rows[producer], rows[second])
]
if not eligible:
    raise RuntimeError("Need two producer vCPUs isolated from the consumer's guest core")
producer, consumer, second = max(eligible, key=lambda group: (
    len({rows[cpu] for cpu in group}), group[:2] == (2, 3), group))
(p / "placement.json").write_text(json.dumps(dict(allowed=allowed, producer=producer, consumer=consumer,
                                                   second_producer=second,
                                                   producers_share_core=rows[producer] == rows[second]),
                                             indent=2) + "\n")
PY
snapshot() {
  date -u
  uptime
  free -h
  df -h "$out" /tmp
  vmstat 1 2
  ps -eo pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,16p'
}
cap="$root/benchmarks/run_with_log.sh"
git archive "$base" -- . ':(exclude)benchmarks/results/**' | tar -x -C "$build/source"
(cd "$build/source" && sha256sum src/producer_log.cpp src/producer_log.h src/recorded_queue.cpp test/test_producer_log_routes.cpp) > "$out/provenance/stock-sources.sha256"
bash "$cap" "$out/config-release.log" cmake -S "$build/source" -B "$build/release" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANGARIA_BUILD_IPC_COMPARISON=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF -DBUILD_TESTING=OFF '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
snapshot > "$out/host/pre-build.log" 2>&1
bash "$cap" "$out/build-stock.log" cmake --build "$build/release" --parallel 4 --target angaria_source_selection_comparison
cp "$build/release/angaria_source_selection_comparison" "$out/bin/stock"
bash "$cap" "$out/apply.log" git -C "$build/source" apply "$study/cached-direct-route.patch"
(cd "$build/source" && sha256sum src/producer_log.cpp src/producer_log.h src/recorded_queue.cpp test/test_producer_log_routes.cpp) > "$out/provenance/candidate-sources.sha256"
bash "$cap" "$out/build-candidate.log" cmake --build "$build/release" --parallel 4 --target angaria_source_selection_comparison
cp "$build/release/angaria_source_selection_comparison" "$out/bin/candidate"
cp "$build/release/CMakeCache.txt" "$out/provenance/release-cache.txt"
(cd "$out" && sha256sum bin/stock bin/candidate) > "$out/provenance/binaries.sha256"
for cohort in smoke formal control; do
  snapshot > "$out/host/pre-$cohort.log" 2>&1
  b="$out/bin/candidate"
  if [[ "$cohort" = control ]]; then b="$out/bin/stock"; fi
  bash "$cap" "$out/$cohort.log" python3 -B "$study/x86.py" collect "$out/host/placement.json" \
    "$out/$cohort" "$out/bin/stock" "$b" --cohort "$cohort"
done
snapshot > "$out/host/post-timing.log" 2>&1
bash "$cap" "$out/config-tests.log" cmake -S "$build/source" -B "$build/diagnostic" -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DANGARIA_BUILD_IPC_COMPARISON=OFF -DANGARIA_ENABLE_DIAGNOSTICS=ON -DBUILD_TESTING=ON '-DCMAKE_CXX_FLAGS=-Wall -Wextra -Werror'
bash "$cap" "$out/build-tests.log" cmake --build "$build/diagnostic" --parallel 4 --target \
  angaria_tests angaria_public_runtime_tests angaria_public_runtime_performance angaria_recorded_admission_tests
pattern='(^|/)(ProducerRouteTest|ProducerLogTest|ProducerLogSegmentation|Recorded|PublicMultiSource|PublicSource|PublicEventFd|PublicPublishing|PublicAllowedLoss|public_runtime_performance)'
bash "$cap" "$out/tests.log" ctest --test-dir "$build/diagnostic" -j 2 --output-on-failure -R "$pattern" --output-junit "$out/tests.xml"
cp "$build/diagnostic/Testing/Temporary/LastTest.log" "$out/LastTest.log"
