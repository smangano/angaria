#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 1 ]]; then
  printf 'Usage: %s WORK\n' "$0" >&2
  exit 2
fi

study=$(cd "$(dirname "$0")" && pwd -P)
python3 -B - "$1" "$study" <<'PY'
from pathlib import Path
import sys
import tarfile

work = Path(sys.argv[1])
sys.path.insert(0, sys.argv[2])
from archive import file_names, identity, valid_name, write_new

evidence = work / "evidence"
names = sorted(file_names(evidence))
if not names or not all(valid_name(name) for name in names):
    raise SystemExit("Evidence contains no payloads or includes invalid names")

payloads = work / "NEO-PAYLOADS.SHA256"
transfer = work / "NEO-TRANSFER.SHA256"
package = work / "neo-evidence.tar"
for path in (payloads, transfer, package):
    if path.exists() or path.is_symlink():
        raise SystemExit(f"Transfer file already exists at {path}")

write_new(payloads, "".join(f"{identity(evidence / name)[1]}  {name}\n" for name in names))
with package.open("xb") as file, tarfile.open(fileobj=file, mode="w", dereference=True) as bundle:
    for name in names:
        bundle.add(evidence / name, arcname=f"evidence/{name}", recursive=False)
    bundle.add(payloads, arcname=payloads.name, recursive=False)
write_new(transfer, f"{identity(package)[1]}  {package.name}\n")
print(f"Packed {len(names):,} Neo evidence payloads in {package}")
PY
