#!/usr/bin/env bash
# Run on the native x86 host. Keep sources and library build products separate from raw observations.
set -euo pipefail
out=$1
work=$2
src=$(git rev-parse --show-toplevel)
study="$src/benchmarks/results/required-progress-publication"
jobs=$(nproc)
if (( jobs > 4 )); then jobs=4; fi
mkdir -p "$out/host" "$out/workflow" "$work"
base=7f4e59c5c8f9464ac68db31940f9185d794fb126
git rev-parse HEAD > "$out/workflow/head.txt"
printf '%s\n' "$base" > "$out/workflow/base.txt"
printf '%s/%s\n' "$GITHUB_RUN_ID" "$GITHUB_RUN_ATTEMPT" > "$out/workflow/run.txt"
cp "$src/.github/workflows/native-width-x86.yml" "$src/benchmarks/results/native-width-x86/collect.sh" "$out/workflow/"
uname -a > "$out/host/uname.log"
test "$(uname -m)" = x86_64
lscpu > "$out/host/lscpu.log"
lscpu -p=CPU,CORE,SOCKET,NODE > "$out/host/topology.csv"
c++ --version > "$out/host/compiler.log"
cmake --version > "$out/host/cmake.log"
python3 - "$out/host" <<'PY'
from itertools import combinations
import json, os, sys
from pathlib import Path
root = Path(sys.argv[1])
allowed = sorted(os.sched_getaffinity(0))
rows = [list(map(int, row.split(",")[:3])) for row in (root/"topology.csv").read_text().splitlines() if not row.startswith("#")]
eligible = [(a[0], b[0]) for a, b in combinations(rows, 2) if a[0] in allowed and b[0] in allowed and a[1] != b[1] and a[2] == b[2]]
if not eligible:
    raise RuntimeError(f"No pair on distinct cores of the same socket among CPUs {allowed}")
pair = (2, 3) if (2, 3) in eligible else eligible[-1]
(root/"affinity.json").write_text(json.dumps(dict(allowed=allowed, producer=pair[0], consumer=pair[1]), indent=2)+"\n")
(root/"cpu-pair.txt").write_text(f"{pair[0]} {pair[1]}\n")
PY
read -r producer consumer < "$out/host/cpu-pair.txt"
snapshot() {
  date -u
  uptime
  free -h
  df -h "$out" /dev/shm
  vmstat 1 3
  ps -eo pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,16p'
}
snapshot > "$out/host/pre-build.log" 2>&1
git archive --format=tar.gz --output="$out/workflow/source.tar.gz" "$base" -- . ':(exclude)benchmarks/results/**'
printf 'CMAKE_COMMAND:INTERNAL=%s\n' "$(command -v cmake)" > "$work/toolchain-seed.txt"
capture="$src/benchmarks/run_with_log.sh"
# Freeze the distinct refined candidate and retain its exact two-file source delta.
delta="$src/benchmarks/results/native-width-x86/inline-native.patch"
expected=493c62c46b1ef432c4c6d6967398c21478a8fc410c58e43205bda2a94ed4942c
printf '%s  %s\n' "$expected" "$delta" | sha256sum -c
helpers="$work/build-helpers"
mkdir "$helpers"
cp "$study"/{ops.py,ops.cpp} "$helpers/"
cp "$delta" "$helpers/native-width-progress.patch"
cp "$delta" "$out/workflow/"
pair="$work/pair"
bash "$capture" "$out/prepare.log" bash "$study/build.sh" prepare "$pair" "$study" "$jobs" "$out/workflow/source.tar.gz" "$work/toolchain-seed.txt"
for arm in baseline candidate; do
  bash "$capture" "$out/build-$arm.log" bash "$study/build.sh" "$arm" "$pair" "$helpers" "$jobs"
  cp "$pair/source/include/angaria/detail/byte_operations.h" "$pair/$arm/byte_operations.h"
  (cd "$pair/$arm" && sha256sum recorded_progress.cpp byte_operations.h angaria_loss_comparison angaria_progress_ops) > "$pair/$arm/build-SHA256SUMS"
done
snapshot > "$out/host/pre-ops.log" 2>&1
label='GitHub Linux x86-64'
a="$pair/baseline"
b="$pair/candidate"
bash "$capture" "$out/ops-controller.log" python3 -B "$study/ops.py" collect \
  "$a/angaria_progress_ops" "$b/angaria_progress_ops" "$out/ops" --host-label "$label" --cpu "$consumer"
snapshot > "$out/host/pre-transport.log" 2>&1
# 75% of the earlier hosted common reference capacities at 64 credits; identical absolute rates in each pair.
bash "$capture" "$out/transport-controller.log" python3 -B "$study/transport.py" collect \
  "$a/angaria_loss_comparison" "$b/angaria_loss_comparison" "$out/transport" --host-label "$label" \
  --cpu-pair "$producer" "$consumer" --fixed-interval-ns 1467 --mixed-interval-ns 2337
snapshot > "$out/host/post-transport.log" 2>&1
bash "$capture" "$out/correctness-controller.log" bash "$study/validation.sh" "$pair" "$out/validation" "$jobs"
