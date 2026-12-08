"""Verify the restored host archives, regressions, per-input samples and plots."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
import tarfile

D = Path(__file__).resolve().parent
STOCK = "4416ed07f305c8f2f1319df1d105f6a583f10c52"


def digest(path):
    with path.open("rb") as file:
        return hashlib.file_digest(file, "sha256").hexdigest()


def check(condition, message):
    if not condition:
        raise ValueError(message)


def verify_host(root, host):
    names = set()
    for line in (root / "SHA256SUMS").read_text().splitlines():
        match = re.fullmatch(r"([0-9a-f]{64}) [ *](.+)", line)
        check(match is not None, "Malformed host checksum entry")
        rel = Path(match[2])
        check(
            not rel.is_absolute() and ".." not in rel.parts and rel not in names,
            "Invalid host checksum path",
        )
        check(digest(root / rel) == match[1], "Host payload checksum differs for " + str(rel))
        names.add(rel)
    files = {f.relative_to(root) for f in root.rglob("*") if f.is_file() and f != root / "SHA256SUMS"}
    if host == "mac":
        # BSD tar adds authenticated AppleDouble metadata beside the original files.
        for rel in files - names:
            data = (root / rel).read_bytes()
            check(
                rel.name.startswith("._")
                and data[:4] == b"\x00\x05\x16\x07"
                and (root / rel.parent / rel.name[2:]).exists(),
                "Unexpected unindexed Mac archive member " + str(rel),
            )
        files = files.intersection(names)
    check(files == names, "Host payload roster differs")
    check((root / "provenance/base.commit").read_text().strip() == STOCK, "Host benchmark baseline differs")
    for file in ("collect.py", "cached-direct-route.patch"):
        check(digest(root / "provenance" / file) == digest(D / file), "Executed input differs " + file)
    tests = (root / "tests.log").read_text()
    check(
        "100% tests passed, 0 tests failed out of " in tests
        and "ProducerRouteTest.CachedForeignDirectRecordsAdvanceOneStepWithoutDecoding" in tests,
        "Diagnostic and recovery tests did not complete",
    )
    for line in (root / "provenance/candidate-sources.sha256").read_text().splitlines():
        sha, file = line.split(maxsplit=1)
        p = Path(file)
        rel = p.parent.name + "/" + p.name
        check(digest(D.parents[2] / rel) == sha, "Candidate source differs from built input " + rel)


def verify_public(path):
    tests = path.read_text()
    check(
        "100% tests passed, 0 tests failed out of " in tests
        and "PublicMultiSource.SharedLogScanBudgetYieldCannotSkipAnEarlierUnknownMember" in tests
        and "RecordedMultiSourceDeath.ReplacementRepairsTheSelectedInputWithoutCertifyingOrCreditingAnother"
        in tests,
        "Public Source and child-process tests did not complete",
    )


def run(helper, *args):
    subprocess.run([sys.executable, "-B", str(D / helper), *map(str, args)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workspace", type=Path)
    parser.add_argument(
        "--generate", action="store_true", help="Regenerate JSON and plots without comparing them"
    )
    args = parser.parse_args()
    base = args.workspace.resolve()
    base.mkdir(parents=True)
    out = base / "results"
    out.mkdir()
    catalog = json.loads((D / "archive-catalog.json").read_text())
    for entry in catalog["files"]:
        file = D / "raw" / entry["archive_path"]
        check(
            file.stat().st_size == entry["bytes"] and digest(file) == entry["sha256"],
            "Restored bundle differs " + file.name,
        )
    with tarfile.open(D / "raw/mac-public-tests.tar.gz", "r:gz") as archive:
        archive.extractall(base / "mac-public-tests", filter="data")
    verify_public(base / "mac-public-tests/tests.log")
    for host in ("mac", "neo"):
        raw = base / host
        with tarfile.open(D / "raw" / (host + ".tar.gz"), "r:gz") as archive:
            archive.extractall(raw, filter="data")
        verify_host(raw, host)
        if host == "neo":
            verify_public(raw / "public-tests.log")
        for name in ("smoke", "formal", "confirm", "control"):
            cohort = raw / name
            meta = json.loads((cohort / "manifest.json").read_text())
            check(meta["cohort"] == name, "Unexpected cohort")
            for arm, binary in meta["binaries"].items():
                if name == "control":
                    arm = "stock"
                check(
                    binary.endswith("/bin/" + arm)
                    and digest(raw / "bin" / arm) == meta["hashes"]["stock" if name == "control" else arm],
                    "Executed worker identity differs",
                )
            output = out / f"{host}-{name}.json"
            run("reconstruct.py", cohort, host, output)
            if not args.generate:
                check(
                    digest(output) == digest(D / "metrics" / output.name),
                    "Derived metrics differ " + output.name,
                )
    run("figures.py", out, out)
    if not args.generate:
        for name in ("shared-scaling.png", "paired-results.png"):
            check(digest(out / name) == digest(D / name), "Derived figure differs " + name)
    print("Verified both host ledgers, both native test runs, all raw trials and graphs")


if __name__ == "__main__":
    main()
