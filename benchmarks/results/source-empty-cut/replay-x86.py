"""Verify each hosted file, validate original measurements and regenerate the figures."""

import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tarfile

from replay import STOCK, STUDY, digest, require, run
from x86 import COHORTS

FIGURES = ("linux-x86-throughput-latency.png", "linux-x86-consumer-cpu.png")


def verify_host(root, meta):
    sums = {}
    for line in (root / "SHA256SUMS").read_text().splitlines():
        sha, name = line.split("  ", 1)
        path = Path(name)
        require(not path.is_absolute() and ".." not in path.parts and path not in sums,
                f"Invalid host checksum path: {name}")
        sums[path] = sha
    roster = {p.relative_to(root) for p in root.rglob("*") if p.is_file() and p != root / "SHA256SUMS"}
    require(roster == sums.keys(), "Hosted evidence roster differs")
    for path, sha in sums.items():
        require(digest(root / path) == sha, f"Hosted evidence differs: {path}")

    prov = root / "provenance"
    require((prov / "base.commit").read_text().strip() == STOCK, "Wrong benchmark baseline")
    require((prov / "workflow.commit").read_text().strip() == meta["headSha"], "Wrong workflow commit")
    require((prov / "run.txt").read_text().strip() == f"{meta['databaseId']}/{meta['attempt']}", "Wrong workflow run")
    for name in ("candidate.patch", "candidate-sources.sha256", "collect.py", "reconstruct.py",
                 "run-x86.sh", "x86.py", "source-empty-cut-x86.yml"):
        local_name = "x86-workflow.yml" if name.endswith(".yml") else name
        require(digest(prov / name) == digest(STUDY / local_name), f"Wrong benchmark input: {name}")

    repo = STUDY.parents[2]
    sources = (prov / "candidate-sources.sha256").read_text().splitlines()
    stock = (prov / "stock-sources.sha256").read_text().splitlines()
    require(len(stock) == len(sources) == 3, "Unexpected source list")
    for candidate_line, stock_line in zip(sources, stock, strict=True):
        expected, name = candidate_line.split("  ", 1)
        stock_sha, stock_name = stock_line.split("  ", 1)
        require(name == stock_name, "Source paths differ between builds")
        data = subprocess.check_output(["git", "show", f"{STOCK}:{name}"], cwd=repo)
        require(hashlib.sha256(data).hexdigest() == stock_sha, f"Wrong stock source: {name}")
        require(digest(repo / name) == expected, f"Wrong checked-out candidate source: {name}")
        require(f"{name}: OK" in (prov / "source-validation.log").read_text(), f"No built source check: {name}")

    cache = (prov / "release-cache.txt").read_text()
    for entry in ("CMAKE_BUILD_TYPE:STRING=Release", "ANGARIA_ENABLE_DIAGNOSTICS:BOOL=OFF",
                  "ANGARIA_BUILD_IPC_COMPARISON:BOOL=ON", "CMAKE_CXX_FLAGS:STRING=-Wall -Wextra -Werror"):
        require(entry in cache, f"Release build differs: {entry}")
    require("x86_64" in (root / "host/uname.log").read_text(), "Unexpected processor architecture")
    require("100% tests passed, 0 tests failed out of " in (root / "tests.log").read_text(), "Strict tests failed")
    require("[       OK ] PublicRuntimePerformance.IdleHigherPriorityInputsReuseOnlyAnUnchangedCut"
            in (root / "LastTest.log").read_text(), "Missing diagnostic test result")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("workspace", type=Path)
    parser.add_argument("--generate", action="store_true")
    args = parser.parse_args()
    output = args.workspace / "results"
    output.mkdir(parents=True)
    raw = STUDY / "raw/x86"
    catalog = json.loads((STUDY / "x86-archive-catalog.json").read_text())
    for entry in catalog["files"]:
        file = raw / entry["archive_path"]
        require(file.stat().st_size == entry["bytes"] and digest(file) == entry["sha256"],
                f"Restored archive differs: {file.name}")
    meta = json.loads((raw / "run.json").read_text())
    require(meta["status"] == "completed" and meta["conclusion"] == "success", "Hosted workflow did not succeed")
    for vm in (1, 2):
        name = f"x86-vm-{vm}"
        bundle = raw / f"{name}.tar.gz"
        checksum = (raw / f"{name}.sha256").read_text().split()
        require(checksum == [digest(bundle), bundle.name], f"Hosted transfer checksum differs: {bundle.name}")
        root = args.workspace / name
        with tarfile.open(bundle, "r:gz") as archive:
            archive.extractall(root, filter="data")
        verify_host(root, meta)
        for cohort in COHORTS:
            metrics = output / f"{name}-{cohort}.json"
            run("x86.py", "verify", root / "host", cohort, metrics)
            if not args.generate:
                require(digest(metrics) == digest(STUDY / "metrics" / metrics.name),
                        f"Hosted metrics differ: {metrics.name}")
    run("x86-figures.py", output, output)
    if not args.generate:
        for name in FIGURES:
            require(digest(output / name) == digest(STUDY / name), f"Hosted figure differs: {name}")
    print("Verified both hosted bundles, original worker inputs, strict tests, raw trials, and graphs.")


if __name__ == "__main__":
    main()
