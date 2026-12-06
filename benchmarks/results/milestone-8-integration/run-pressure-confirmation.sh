#!/usr/bin/env bash
set -euo pipefail

primary=$1
evidence=$2
source="$primary/head-source"
capture="$source/benchmarks/run_with_log.sh"
work="$primary/build"
mkdir "$evidence"
for side in base head; do
  git -C "$primary/$side-source" rev-parse HEAD > "$evidence/$side.commit"
  sha256sum "$work/$side/release/angaria_m8_composed_qualification" > "$evidence/$side-executable.SHA256"
done
bash "$capture" "$evidence/before.log" bash "$primary/run-integration.sh" snapshot "$work"
printf '%s\n' base head head base base head > "$evidence/plan.txt"
attempt=0
while read -r side; do
  attempt=$((attempt + 1))
  tag=$(printf '%02d-%s' "$attempt" "$side")
  bash "$capture" "$evidence/$tag.log" taskset -c 2-5 \
    "$work/$side/release/angaria_m8_composed_qualification" pressure "$evidence/$tag" 4096
done < "$evidence/plan.txt"
bash "$capture" "$evidence/after.log" bash "$primary/run-integration.sh" snapshot "$work"
