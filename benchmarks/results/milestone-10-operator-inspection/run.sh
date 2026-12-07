#!/usr/bin/env bash
set -euo pipefail

build=$(cd "$1" && pwd -P)
output=$2
root=$(cd "$(dirname "$0")/../../.." && pwd -P)
runner="$build/angaria_operator_task_status_cost"
pairs=120
mkdir "$output"
workspace=$(mktemp -d)
trap 'rm -rf "$workspace"' EXIT

cp "$build/CMakeCache.txt" "$output/CMakeCache.txt"
cp "$build/CMakeFiles/angaria_operator_task_status_cost.dir/flags.make" "$output/flags.make"
python3 - "$runner" <<'PY' > "$output/executable.sha256"
import hashlib
from pathlib import Path
import sys

binary = Path(sys.argv[1])
print(hashlib.sha256(binary.read_bytes()).hexdigest(), binary.name)
PY
snapshot="$root/benchmarks/results/milestone-8-integration/run-integration.sh"
bash "$snapshot" snapshot "$workspace" > "$output/before.log" 2>&1
for tasks in 1 16 64; do
  "$runner" "$workspace/tasks-$tasks" "$tasks" "$pairs" \
    > "$output/tasks-$tasks.stdout.csv" 2> "$output/tasks-$tasks.stderr.log"
done
bash "$snapshot" snapshot "$workspace" > "$output/after.log" 2>&1
