#!/usr/bin/env bash
set -euo pipefail

python=$1
build=$(cd "$2" && pwd -P)
output=$3
root=$(cd "$(dirname "$0")/../../.." && pwd -P)
mkdir "$output"
snapshot="$root/benchmarks/results/milestone-8-integration/run-integration.sh"

cp "$build/CMakeCache.txt" "$output/CMakeCache.txt"
cp "$build/CMakeFiles/angaria_config.dir/flags.make" "$output/flags.make"
"$python" -B - "$build" <<'PY' > "$output/tool-identity.log"
import hashlib
from pathlib import Path
import platform
import sys
import yaml

build = Path(sys.argv[1])
print("Python", platform.python_version(), "PyYAML", yaml.__version__)
for name in ("angaria_config", "angaria_convert.py", "config_source.py"):
    print(hashlib.sha256((build / name).read_bytes()).hexdigest(), name)
PY
bash "$snapshot" snapshot "$output" > "$output/before.log" 2>&1
"$python" -B "$root/benchmarks/configuration_tool_cost.py" "$build/angaria_config" "$build/angaria_convert.py" \
    > "$output/configuration.stdout.csv" 2> "$output/configuration.stderr.log"
bash "$snapshot" snapshot "$output" > "$output/after.log" 2>&1
