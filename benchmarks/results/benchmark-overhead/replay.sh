#!/usr/bin/env bash
set -euo pipefail

study=$(cd "$(dirname "$0")" && pwd -P)
python=${ANGARIA_BENCHMARK_PYTHON:-python3}
symbolizer=${LLVM_SYMBOLIZER:-llvm-symbolizer}
work=$1
mkdir "$work"
for bundle in "$study"/raw/*.tar.gz; do
  name=$(basename "$bundle" .tar.gz)
  "$python" -B "$study/bundle.py" unpack "$bundle" "$work/$name"
done

"$python" -B "$study/render.py" \
  --host mac "$work/mac/timings" --host neo "$work/neo/timings" \
  --host linux-x86 "$work/linux-x86/timings" --mac-start-wait "$work/mac-start-wait/mixed" \
  --output "$work/figures"
cmp "$study/aggregate.json" "$work/figures/aggregate.json"
"$python" -B "$study/profile.py" verify "$work/neo-profiles/profiles-02"
"$python" -B "$study/profile.py" verify "$work/neo-profiles/profiles-03"
cmp "$work/neo-profiles/profiles-02/summary.json" "$study/neo-profile.json"
cmp "$work/neo-profiles/profiles-03/summary.json" "$study/neo-cache-faults.json"
"$python" -B "$study/profile.py" lines "$work/neo-profiles/profiles-02" "$work/source-lines.json" \
  --symbolizer "$symbolizer"
"$python" -B - "$work/source-lines.json" "$study/neo-source-lines.json" <<'PY'
import json
from pathlib import Path
import sys

actual, expected = (json.loads(Path(path).read_text()) for path in sys.argv[1:])
if actual["cells"] != expected["cells"]:
    raise SystemExit("Inline source attribution differs from the checked-in counts")
PY
"$python" -B "$study/overhead.py" verify "$work/ci-smoke/review-smoke"
"$python" -B "$study/check-verifier.py" "$work/ci-smoke/review-smoke"
echo "Reproduced the timing, start-wait, counter and source-line results"
