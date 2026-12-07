#!/usr/bin/env bash
set -euo pipefail

build=$1
output=$2
host=$3
commit=$4
shift 4
study=$(cd "$(dirname "$0")" && pwd -P)
source=$(cd "$study/../../.." && pwd -P)
capture="$source/benchmarks/run_with_log.sh"
mkdir -p "$(dirname "$output")"
mkdir "$output"
snapshot()
{
  date -u
  uname -sm
  uptime
  case "$(uname -s)" in
    Darwin)
      sysctl -n machdep.cpu.brand_string hw.ncpu hw.memsize
      top -l 2 -s 1 -n 12 -o cpu
      ;;
    Linux)
      lscpu
      vmstat 1 3
      ps -eo pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,16p'
      ;;
  esac
  df -h "$output"
}

status=0
snapshot > "$output/timing-before.log" 2>&1
bash "$capture" "$output/transport-launch.log" python3 -B "$study/transport.py" collect \
  --candidate "$build/angaria_loss_comparison" --candidate-source "$source" --candidate-commit "$commit" \
  --host-label "$host" --output "$output/transport" "$@" || status=$?
bash "$capture" "$output/composed-launch.log" python3 -B "$study/composed.py" collect \
  "$build/angaria_m8_composed_qualification" "$output/composed" || status=$?
snapshot > "$output/timing-after.log" 2>&1
exit "$status"
