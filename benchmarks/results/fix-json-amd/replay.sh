#!/usr/bin/env bash
set -euo pipefail

root=$(cd "${1:-.}" && pwd -P)
study="$root/benchmarks/results/fix-json-amd"
scratch=$(mktemp -d)
trap 'rm -rf "$scratch"' EXIT

runners=()
for evidence in "$study"/raw/qualification/fix-json-amd-runner-*; do
  if [[ ! -f "$evidence/summary.json" ]]; then continue; fi
  runner="$(basename "$evidence")"
  name="linux-x86-64-${runner##*-}"
  output="$scratch/$name.json"
  python3 -B "$root/benchmarks/fix_json_amd.py" verify \
    --evidence "$evidence/timing" --summary "$output"
  cmp "$evidence/summary.json" "$output"
  cmp "$study/summaries/$name.json" "$output"

  python3 -B - "$root/benchmarks" "$evidence" <<'PY'
import json
from pathlib import Path
import sys

sys.path.insert(0, sys.argv[1])
from fix_json_amd_asm import instruction_metrics
from loss_study import require, sha256

evidence = Path(sys.argv[2])
assembly = evidence / "asm"
metadata = json.loads((assembly / "summary.json").read_text())
timing = json.loads((evidence / "timing/manifest.json").read_text())
for revision in metadata["revisions"]:
    side = revision["side"]
    output = assembly / side
    require(revision["commit"] == timing["sources"][side]["commit"],
            f"{side}: assembly source differs from measurement source")
    require(revision["worker_sha256"] == timing["builds"][side]["sha256"]["executable"]
            == sha256(output / "worker.elf"), f"{side}: assembly worker differs from measured worker")
    for row in revision["symbols"]:
        metrics = instruction_metrics((output / row["file"]).read_text())
        require(all(row[key] == value for key, value in metrics.items()),
                f"{side}: assembly metrics differ for {row['name']}")
print(f"Verified linked assembly and measured worker identity for {timing['runner']}")
PY
  cmp "$study/summaries/$name-asm.json" "$evidence/asm/summary.json"
  runners+=(--runner "$output" "$evidence/asm/summary.json")
done

if [[ ${#runners[@]} -eq 0 ]]; then
  echo "Restore the AMD qualification artifacts before replay." >&2
  exit 1
fi
python3 -B "$study/report_tables.py" "${runners[@]}" \
  --markdown "$scratch/TABLES.md" --plot-directory "$scratch"
cmp "$study/TABLES.md" "$scratch/TABLES.md"
for figure in "$scratch"/*-variants.svg; do
  cmp "$figure" "$study/$(basename "$figure")"
done

mac="$study/raw/local-smoke"
python3 -B "$root/benchmarks/fix_json_amd.py" verify \
  --evidence "$mac/timing" --summary "$scratch/mac-local-smoke.json"
cmp "$mac/summary.json" "$scratch/mac-local-smoke.json"
