#!/usr/bin/env bash
set -euo pipefail

binary=$1
output=$2
host=$3
scope=$4
shift 4
study=$(cd "$(dirname "$0")" && pwd -P)
source=$(cd "$study/../../.." && pwd -P)
python=${ANGARIA_BENCHMARK_PYTHON:-python3}
collector="$study/overhead.py"
capture="$source/benchmarks/run_with_log.sh"
commit=${ANGARIA_BENCHMARK_COMMIT:-$(git -C "$source" rev-parse HEAD)}

case "$scope" in
  full) saturation_rounds=6 ;;
  confirm) saturation_rounds=4 ;;
  *) echo 'Choose full or confirm timing scope' >&2; exit 2 ;;
esac
worker_options=(--messages 8192 --warmup 512)
if (($#)); then
  test "$#" = 2
  worker_options+=(--cpu-pair "$1" "$2")
fi
mkdir -p "$(dirname "$output")"
mkdir "$output"
cp "$(dirname "$binary")/CMakeCache.txt" "$output/CMakeCache.txt"
cp "$(dirname "$binary")/CMakeFiles/angaria_loss_comparison.dir/flags.make" "$output/worker-flags.make"
cp "$(dirname "$binary")/CMakeFiles/angaria.dir/flags.make" "$output/runtime-flags.make"
cp "$(dirname "$binary")/CMakeFiles/angaria_loss_comparison.dir/link.txt" "$output/worker-link.txt"
printf '%s\n' "$commit" > "$output/source-commit.txt"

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

collect()
{
  local name=$1
  shift
  bash "$capture" "$output/$name.log" "$python" -B "$collector" collect "$binary" "$output/$name" \
    --host-label "$host" --source-commit "$commit" "${worker_options[@]}" "$@"
}

snapshot > "$output/before.log" 2>&1
collect aa --aa --cases mixed-64-to-1024 --profiles recover-none --credits 64 --intervals-ns 0 --rounds 6
collect saturation --credits 8 64 --intervals-ns 0 --rounds "$saturation_rounds"
for workload in fixed-64 mixed-64-to-1024; do
  for credit in 8 64; do
    percentages=(75)
    if [[ "$scope" == full && "$credit" == 64 ]]; then percentages=(25 50 75 90); fi
    intervals=$("$python" -B "$collector" rates "$output/saturation" \
      --case "$workload" --credits "$credit" --percent "${percentages[@]}")
    read -r -a intervals_args <<< "$intervals"
    test "${#intervals_args[@]}" = "${#percentages[@]}"
    printf '%s\t%s\t%s\t%s\n' "$workload" "$credit" "${percentages[*]}" "$intervals" >> "$output/rates.tsv"
    collect "paced-$workload-$credit" --cases "$workload" --credits "$credit" \
      --intervals-ns "${intervals_args[@]}" --rounds 4
  done
done
snapshot > "$output/after.log" 2>&1
