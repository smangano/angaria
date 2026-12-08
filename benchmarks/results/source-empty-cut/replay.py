"""Verify host checksums and regenerate metrics and figures from original evidence."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys
import tarfile


STUDY = Path(__file__).resolve().parent
STOCK = "9f3e8f0714e4933f99ccc2c9f181296825b08f5a"
COHORTS = ("smoke", "formal", "control")
FIGURES = ("throughput-latency.png", "consumer-cpu-tail.png")


def digest(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def ledger(root):
    paths = sorted(path for path in root.rglob("*") if path.is_file() and path != root / "SHA256SUMS")
    return "".join(f"{digest(path)}  {path.relative_to(root).as_posix()}\n" for path in paths)


def require(test, message):
    if not test:
        raise ValueError(message)


def verify_host(root):
    require((root / "SHA256SUMS").read_text() == ledger(root), "Host payload roster or checksum differs")
    provenance = root / "provenance"
    require((provenance / "base.commit").read_text().strip() == STOCK, "Wrong baseline commit")
    for name in ("collect.py", "candidate.patch", "candidate-sources.sha256"):
        require(digest(provenance / name) == digest(STUDY / name), f"Executed input differs: {name}")
    tests = (root / "tests.log").read_text()
    details = (root / "tests-detail.log").read_text()
    require("100% tests passed, 0 tests failed out of " in tests, "Strict tests did not pass")
    require("[       OK ] PublicRuntimePerformance.IdleHigherPriorityInputsReuseOnlyAnUnchangedCut" in details,
            "Missing diagnostic test result")


def run(name, *args):
    subprocess.run([sys.executable, "-B", str(STUDY / name), *map(str, args)], check=True)


def reconstruct(root, host, output, generate, label, cohorts=COHORTS, options=()):
    for cohort in cohorts:
        metrics = output / f"{label}-{cohort}.json"
        run("reconstruct.py", root, host, cohort, metrics, *options)
        if not generate:
            require(digest(metrics) == digest(STUDY / "metrics" / metrics.name),
                    f"Derived metrics differ: {metrics.name}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workspace", type=Path)
    parser.add_argument("--generate", action="store_true", help="Generate metrics and figures for the first time")
    args = parser.parse_args()
    output = args.workspace / "results"
    output.mkdir(parents=True)
    catalog = json.loads((STUDY / "archive-catalog.json").read_text())
    for entry in catalog["files"]:
        path = STUDY / "raw" / entry["archive_path"]
        require(path.stat().st_size == entry["bytes"] and digest(path) == entry["sha256"],
                f"Restored archive checksum differs: {path.name}")
    for host in ("mac", "neo"):
        root = args.workspace / host
        with tarfile.open(STUDY / "raw" / f"{host}.tar.gz") as archive:
            archive.extractall(root, filter="data")
        verify_host(root)
        reconstruct(root, host, output, args.generate, host)
        if host == "neo":
            reconstruct(root / "stock-duplicate", host, output, args.generate, "neo-duplicate-stock",
                        options=("--duplicate-stock",))
        else:
            require(digest(root / "provenance" / "collect-single.py") == digest(STUDY / "collect-single.py"),
                    "Single-input collector differs")
            reconstruct(root, host, output, args.generate, "mac-single-repeat", ("formal", "control"),
                        ("--single-input",))
    run("figures.py", output, output)
    if not args.generate:
        for name in FIGURES:
            require(digest(output / name) == digest(STUDY / name), f"Derived figure differs: {name}")
    print("Verified both host ledgers, strict test logs, raw timing trials, and figures.")


if __name__ == "__main__":
    main()
