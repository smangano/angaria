#!/usr/bin/env bash
set -euo pipefail

if [[ $# -ne 2 ]]; then
  printf 'Usage: %s RECEIPT_DIR EVIDENCE_DIR\n' "$0" >&2
  exit 2
fi

study=$(cd "$(dirname "$0")" && pwd -P)
python3 -B - "$1" "$2" "$study" <<'PY'
from pathlib import Path
import shutil
import sys
import tarfile
import tempfile

receipt, destination = map(Path, sys.argv[1:3])
sys.path.insert(0, sys.argv[3])
from archive import BLOCK_SIZE, file_names, identity, valid_name, write_new

if destination.exists() or destination.is_symlink():
    raise SystemExit(f"Neo evidence already exists at {destination}")
package = receipt / "neo-evidence.tar"
transfer = receipt / "NEO-TRANSFER.SHA256"
if any(path.is_symlink() or not path.is_file() for path in (package, transfer)):
    raise SystemExit("Expected the original regular Neo transfer files")

transfer_check = f"{identity(package)[1]}  {package.name}\n"
if transfer.read_bytes() != transfer_check.encode("utf-8"):
    raise SystemExit("Neo transfer archive SHA-256 differs from the transport ledger")

destination.parent.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory(dir=destination.parent, prefix=".neo-receive-") as temporary:
    staging = Path(temporary)
    evidence = staging / "evidence"
    payloads = staging / "NEO-PAYLOADS.SHA256"
    with tarfile.open(package, mode="r:") as bundle:
        for member in bundle:
            name = member.name
            if (not valid_name(name) or not member.isfile()
                    or not (name == payloads.name or name.startswith("evidence/"))):
                raise SystemExit(f"Unexpected Neo archive member {name!r}")
            target = staging / name
            target.parent.mkdir(parents=True, exist_ok=True)
            with bundle.extractfile(member) as original, target.open("xb") as copy:
                shutil.copyfileobj(original, copy, length=BLOCK_SIZE)

    names = sorted(file_names(evidence))
    observed = "".join(f"{identity(evidence / name)[1]}  {name}\n" for name in names)
    if not names or payloads.read_bytes() != observed.encode("utf-8"):
        raise SystemExit("Neo payload inventory or SHA-256 differs from the file ledger")

    proof = evidence / "setup/neo-transfer"
    proof.mkdir(parents=True)
    write_new(proof / transfer.name, transfer_check)
    write_new(proof / payloads.name, observed)
    message = f"Verified Neo transfer SHA-256 and all {len(names):,} payloads"
    write_new(proof / "verification.log", message + "\n")

    destination.mkdir()
    for path in sorted(evidence.iterdir()):
        path.rename(destination / path.name)
    print(message)
PY
