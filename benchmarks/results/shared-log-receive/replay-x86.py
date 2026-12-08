"""Replay both hosted x86-64 jobs from the archived runner evidence."""

import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import subprocess
import sys
import tarfile
import xml.etree.ElementTree as ET

from replay import D, STOCK, check, digest, verify_host

HOSTED_RUN = "47989164091/1"
WORKFLOW = "d32b37813b8254e43cbb04e1e1444d9d4dadd3fb"


def topology(root):
    placement = json.loads((root / "host/placement.json").read_text())
    rows = csv.reader(io.StringIO((root / "host/topology.csv").read_text()))
    cores = {int(row[0]): tuple(row[1:3]) for row in rows if row and not row[0].startswith("#")}
    producer, consumer, second = (placement[k] for k in ("producer", "consumer", "second_producer"))
    check(
        len({producer, consumer, second}) == 3
        and {producer, consumer, second} <= set(placement["allowed"]),
        "Physical placement must use distinct allowed vCPUs",
    )
    check(
        cores[consumer] not in (cores[producer], cores[second])
        and placement["producers_share_core"] == (cores[producer] == cores[second]),
        "Hosted consumer must have a separate guest core",
    )
    check("x86_64" in (root / "host/uname.log").read_text(), "Wrong hosted architecture")


def verify_build(root):
    verify_host(root, "x86")
    check(
        (root / "provenance/run.txt").read_text().strip() == HOSTED_RUN
        and (root / "provenance/workflow.commit").read_text().strip() == WORKFLOW,
        "Hosted workflow provenance differs",
    )
    for name in ("reconstruct.py", "x86.py", "run-x86.sh"):
        check(digest(root / "provenance" / name) == digest(D / name), "Hosted collection helper differs")
    cache = (root / "provenance/release-cache.txt").read_text()
    for entry in (
        "CMAKE_BUILD_TYPE:STRING=Release",
        "ANGARIA_ENABLE_DIAGNOSTICS:BOOL=OFF",
        "CMAKE_CXX_FLAGS:STRING=-Wall -Wextra -Werror",
    ):
        check(entry in cache, "Hosted build flags differ")
    for line in (root / "provenance/stock-sources.sha256").read_text().splitlines():
        expected, path = line.split()
        original = subprocess.check_output(["git", "show", STOCK + ":" + path], cwd=D)
        check(hashlib.sha256(original).hexdigest() == expected, "Stock source differs from pinned baseline")
    suite = ET.parse(root / "tests.xml").getroot()
    cases = suite.findall(".//testcase")
    check(
        suite.attrib["failures"] == "0"
        and suite.get("errors", "0") == "0"
        and int(suite.attrib["tests"]) == len(cases)
        and all(case.find("failure") is None and case.find("error") is None for case in cases),
        "Native diagnostic suite failed",
    )
    names = {case.attrib["name"] for case in cases}
    check(
        any("CachedForeignDirectRecordsAdvanceOneStepWithoutDecoding" in n for n in names)
        and any("SharedLogScanBudgetYieldCannotSkipAnEarlierUnknownMember" in n for n in names),
        "Focused route and Source tests are missing",
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("--generate", action="store_true")
    args = parser.parse_args()
    args.work.mkdir(parents=True)
    result = args.work / "results"
    result.mkdir()
    raw = D / "raw/x86"
    catalog = json.loads((D / "x86-archive-catalog.json").read_text())
    for row in catalog["files"]:
        path = raw / row["archive_path"]
        check(
            path.stat().st_size == row["bytes"] and digest(path) == row["sha256"], "Hosted bundle differs"
        )
    for vm in (1, 2):
        folder = args.work / f"vm-{vm}"
        with tarfile.open(raw / f"x86-vm-{vm}.tar.gz", "r:gz") as archive:
            archive.extractall(folder, filter="data")
        topology(folder)
        verify_build(folder)
        for name in ("smoke", "formal", "control"):
            cohort = folder / name
            manifest = json.loads((cohort / "manifest.json").read_text())
            for arm, exe in manifest["binaries"].items():
                expected = "stock" if name == "control" else arm
                check(
                    exe.endswith("/bin/" + expected)
                    and digest(folder / "bin" / expected) == manifest["hashes"][arm],
                    "The executed hosted binary differs",
                )
            dest = result / f"x86-vm-{vm}-{name}.json"
            subprocess.run(
                [
                    sys.executable,
                    "-B",
                    str(D / "x86.py"),
                    "verify",
                    str(folder / "host/placement.json"),
                    str(cohort),
                    str(dest),
                ],
                check=True,
            )
            if not args.generate:
                check(digest(dest) == digest(D / "metrics" / dest.name), "Hosted metrics differ")
    subprocess.run([sys.executable, "-B", str(D / "x86-figures.py"), str(result), str(result)], check=True)
    if not args.generate:
        for name in ("linux-x86-scaling.png", "linux-x86-pairs.png"):
            check(digest(result / name) == digest(D / name), f"Hosted figure differs {name}")
    print("Verified both x86-64 ledgers, worker/source identities, diagnostic suites, metrics and figures")


if __name__ == "__main__":
    main()
