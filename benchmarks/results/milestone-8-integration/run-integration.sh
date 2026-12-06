#!/usr/bin/env bash
set -euo pipefail

if [[ "$1" == snapshot ]]; then
  date -u
  uname -sm
  uptime
  df -h "$2" /tmp
  if [[ "$(uname -s)" == Darwin ]]; then
    pmset -g therm
    top -l 4 -s 2 -o cpu -n 13 -stats pid,command,cpu,time,threads,mem
  else
    LC_ALL=C vmstat 1 4
    ps -Ao pid,comm,pcpu,rss --sort=-pcpu | sed -n '1,15p'
    LC_ALL=C lscpu
    df -h /dev/shm
  fi
  exit
fi

phase=$1
head=$2
base=$3
work=$4
evidence=$5
label=$6
capture="$head/benchmarks/run_with_log.sh"
study="$head/benchmarks/results/milestone-8-final-qualification"
mkdir -p "$evidence/setup" "$evidence/logs"

ordinary()
{
  local collection=$1
  local timing=(env)
  if [[ -n "${ANGARIA_TIMING_CPUS:-}" ]]; then
    timing=(taskset -c "$ANGARIA_TIMING_CPUS")
  fi
  bash "$capture" "$evidence/logs/before-$collection.log" bash "$0" snapshot "$work"
  bash "$capture" "$evidence/logs/$collection.log" "${timing[@]}" python3 -B "$study/ordinary.py" \
    --head-root "$head" collect --base-root "$base" \
    --base-executable "$work/base/release/angaria_ipc_comparison" --base-commit "$(cat "$evidence/setup/base.commit")" \
    --head-executable "$work/head/release/angaria_ipc_comparison" --head-commit "$(cat "$evidence/setup/head.commit")" \
    --output "$evidence/$collection" --host-label "$label"
}

case "$phase" in
  build)
    git -C "$base" rev-parse HEAD > "$evidence/setup/base.commit"
    git -C "$head" rev-parse HEAD > "$evidence/setup/head.commit"
    git -C "$head" diff HEAD^ HEAD > "$evidence/setup/version.diff"
    test "$(git -C "$head" rev-parse HEAD^)" = "$(cat "$evidence/setup/base.commit")"
    test "$(git -C "$head" diff --name-only HEAD^ HEAD)" = VERSION
    bash "$study/run-host.sh" release "$base" "$base" "$work/base" "$evidence/base" "$label"
    bash "$study/run-host.sh" release "$head" "$base" "$work/head" "$evidence/head" "$label"
    base_objects="$work/base/release/CMakeFiles/angaria.dir"
    head_objects="$work/head/release/CMakeFiles/angaria.dir"
    (cd "$base_objects" && find . -name '*.o' -type f | LC_ALL=C sort) > "$evidence/setup/base-runtime-objects.txt"
    (cd "$head_objects" && find . -name '*.o' -type f | LC_ALL=C sort) > "$evidence/setup/head-runtime-objects.txt"
    cmp "$evidence/setup/base-runtime-objects.txt" "$evidence/setup/head-runtime-objects.txt"
    while IFS= read -r object; do
      if cmp -s "$base_objects/$object" "$head_objects/$object"; then
        comparison=byte-identical
      else
        comparison=different
      fi
      printf '%s\t%s\n' "${object#./}" "$comparison"
    done < "$evidence/setup/base-runtime-objects.txt" > "$evidence/setup/runtime-objects.tsv"
    bash "$study/run-host.sh" strict "$head" "$base" "$work/head" "$evidence" "$label"
    ;;
  time)
    if [[ -n "${ANGARIA_TIMING_CPUS:-}" ]]; then
      timing=(taskset -c "$ANGARIA_TIMING_CPUS")
    else
      timing=(env)
    fi
    printf '%s\n' "${ANGARIA_TIMING_CPUS:-native scheduler}" > "$evidence/setup/timing-cpus.txt"
    ordinary ordinary
    bash "$capture" "$evidence/logs/before-composed.log" bash "$0" snapshot "$work"
    mkdir "$evidence/composed"
    composed="$work/head/release/angaria_m8_composed_qualification"
    if [[ "$(uname -s)" == Darwin ]]; then
      shasum -a 256 "$composed" > "$evidence/composed/executable.SHA256"
    else
      sha256sum "$composed" > "$evidence/composed/executable.SHA256"
    fi
    bash "$capture" "$evidence/composed/pressure.log" "${timing[@]}" \
      "$composed" pressure "$evidence/composed/pressure" 4096
    bash "$capture" "$evidence/logs/after-composed.log" bash "$0" snapshot "$work"
    ;;
  confirm)
    ordinary ordinary-confirmation
    bash "$capture" "$evidence/logs/after-ordinary-confirmation.log" bash "$0" snapshot "$work"
    ;;
  *) exit 2 ;;
esac
