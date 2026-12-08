#!/usr/bin/env bash
set -euo pipefail
study=$(cd "$(dirname "$0")" && pwd -P)
prior="$study/../benchmark-overhead"
python=${ANGARIA_BENCHMARK_PYTHON:-python3}
symbolizer=${LLVM_SYMBOLIZER:-llvm-symbolizer}
objdump=${LLVM_OBJDUMP:-llvm-objdump}
nm=${LLVM_NM:-llvm-nm}
work=$1
mkdir "$work"
work=$(cd "$work" && pwd -P)
results="$work/results"
mkdir "$results"
export MPLCONFIGDIR="$work/matplotlib-cache"
export MPLBACKEND=Agg

# Authenticate the restored bundle bytes against their Git-tracked catalog before
# trusting any tar member, even when the maintainer NAS is currently offline.
"$python" -B - "$study" "$work" "$prior/bundle.py" <<'PY'
import hashlib
import json
from pathlib import Path
import subprocess
import sys

study, work, unpacker = map(Path, sys.argv[1:])
entries = json.loads((study / "archive-catalog.json").read_text())["files"]
raw = study / "raw"
expected = {e["archive_path"] for e in entries}
if not entries or {p.name for p in raw.iterdir()} != expected:
    raise SystemExit("Restored archive bundle set differs from catalog")
for entry in entries:
    name = entry["archive_path"]
    if Path(name).name != name or not name.endswith(".tar.gz"):
        raise SystemExit("Unexpected catalog bundle name")
    path = raw / name
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    if path.is_symlink() or path.stat().st_size != entry["bytes"] or digest.hexdigest() != entry["sha256"]:
        raise SystemExit("Restored bundle differs: " + name)
    subprocess.run([sys.executable, "-B", str(unpacker), "unpack", str(path), str(work / name[:-7])],check=True)
PY

profile=${ANGARIA_PRIOR_PROFILE:-}
if [[ -z "$profile" ]]; then
  bundle="$prior/raw/neo-profiles.tar.gz"
  "$python" -B - "$prior/archive-catalog.json" "$bundle" <<'PY'
import hashlib
import json
from pathlib import Path
import sys
catalog, bundle = map(Path, sys.argv[1:])
entry, = [e for e in json.loads(catalog.read_text())["files"] if e["archive_path"] == bundle.name]
h = hashlib.sha256()
with bundle.open("rb") as stream:
    for block in iter(lambda: stream.read(1024 * 1024), b""):
        h.update(block)
if bundle.stat().st_size != entry["bytes"] or h.hexdigest() != entry["sha256"]:
    raise SystemExit("Prior profiling bundle differs from its tracked catalog")
PY
  "$python" -B "$prior/bundle.py" unpack "$bundle" "$work/prior-neo-profiles"
  profile="$work/prior-neo-profiles/profiles-02"
fi
"$python" -B "$study/phase_profile.py" "$profile" "$study/phase-summary.json" --verify \
  --symbolizer "$symbolizer" --objdump "$objdump"
"$python" -B "$study/plot_phase.py" "$study/phase-summary.json" "$results/phase-cost.png"

for host in mac neo; do
  evidence="$work/$host-host"
  builds="$evidence/builds"
  patch -s -o "$results/$host-candidate.cpp" "$builds/baseline/recorded_progress.cpp" \
    "$study/native-width-progress.patch"
  cmp "$results/$host-candidate.cpp" "$builds/candidate/recorded_progress.cpp"
  "$python" -B - "$evidence" <<'PY'
import hashlib
import json
from pathlib import Path
import re
import sys

evidence = Path(sys.argv[1])
for target, binary in (("ops", "angaria_progress_ops"), ("transport", "angaria_loss_comparison")):
    manifest = json.loads((evidence / target / "manifest.json").read_text())
    for arm in ("baseline", "candidate"):
        if target == "transport":
            build_source = evidence / "builds" / arm / "recorded_progress.cpp"
            if build_source.read_bytes() != (evidence / target / arm / "recorded_progress.cpp").read_bytes():
                raise SystemExit(f"{arm} transport source differs from the frozen build snapshot")
        executable = evidence / "builds" / arm / binary
        if hashlib.sha256(executable.read_bytes()).hexdigest() != manifest["builds"][arm]["binary_sha256"]:
            raise SystemExit(f"{target} used a different {arm} executable")
for suite in ("progress", "storage", "attachment"):
    log = (evidence / "validation" / (suite + ".log")).read_text()
    ran = re.findall(r"^\[==========\] (\d+) tests? from .* ran\.", log, re.M)
    passed = re.findall(r"^\[  PASSED  \] (\d+) tests?\.", log, re.M)
    if len(passed) != 1 or passed != ran or int(passed[0]) < 1 or re.search(r"^\[  FAILED  \]", log, re.M):
        raise SystemExit("Incomplete or unsuccessful functional suite: " + suite)
    print(f"{evidence.name}: {suite} passed {passed[0]} tests")
PY
  "$python" -B "$study/transport.py" verify "$evidence/transport"
done
# ops.py render verifies both operation roots including raw clock ticks and returned fields.
"$python" -B "$study/ops.py" render --host mac "$work/mac-host/ops" --host neo "$work/neo-host/ops" --output "$results"
"$python" -B "$study/render_transport.py" --host Neo "$work/neo-host/transport" \
  --host 'Mac Studio' "$work/mac-host/transport" --output "$results"
"$python" -B "$study/codegen.py" "$work/neo-host/builds" "$results/codegen-neo.json" --nm "$nm" --objdump "$objdump"
"$python" -B "$study/none_control.py" verify "$work/mac-host/none" --output "$results/none-control.json"
for name in operation-costs transport-results codegen-neo none-control; do
  cmp "$study/$name.json" "$results/$name.json"
done
"$python" -B - "$study" "$results" <<'PY'
from pathlib import Path
import sys
from PIL import Image
study, results = map(Path, sys.argv[1:])
for name in ("operation-costs.png", "transport.png", "phase-cost.png"):
    with Image.open(study / name) as expected, Image.open(results / name) as actual:
        if expected.size != actual.size or expected.convert("RGBA").tobytes() != actual.convert("RGBA").tobytes():
            raise SystemExit("Reconstructed figure pixels differ: " + name)
print("Reproduced phase profiles, frozen code generation, direct timing, transport results and all three figures")
PY
