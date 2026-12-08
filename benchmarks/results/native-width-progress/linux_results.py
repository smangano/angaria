"""Verify a native x86-64 cohort and summarize the six same-host transport pairs."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check_evidence(raw, reference, candidate, transport):
    manifest = transport.read(raw / "transport/manifest.json")
    host = raw / "host"
    if (
        manifest["system"] != "Linux"
        or "x86_64" not in (host / "uname.log").read_text().split()
    ):
        raise ValueError("Missing native Linux x86-64 evidence")
    cpu = transport.read(host / "affinity.json")
    pair = [cpu["producer"], cpu["consumer"]]
    locations = {}
    for row in (host / "topology.csv").read_text().splitlines():
        if not row.startswith("#"):
            index, core, socket = map(int, row.split(",")[:3])
            locations[index] = (core, socket)
    first, second = [locations[index] for index in pair]
    if (
        first[0] == second[0]
        or first[1] != second[1]
        or not set(pair).issubset(cpu["allowed"])
        or manifest["settings"]["cpu_pair"] != pair
    ):
        raise ValueError("Wrong core placement")
    ops = transport.read(raw / "ops/manifest.json")
    if ops["settings"]["cpu"] != pair[1]:
        raise ValueError("The focused worker ran on a different CPU")
    for arm, source in (
        ("baseline", reference / "src/recorded_progress.cpp"),
        ("candidate", candidate),
    ):
        for copy in (
            raw / "transport" / arm / "recorded_progress.cpp",
            raw / "builds" / arm / "recorded_progress.cpp",
        ):
            if copy.read_bytes() != source.read_bytes():
                raise ValueError(
                    f"{arm} measured source differs from the qualification source"
                )
        for target, record in (
            ("angaria_loss_comparison", manifest),
            ("angaria_progress_ops", ops),
        ):
            if (
                digest(raw / "builds" / arm / target)
                != record["builds"][arm]["binary_sha256"]
            ):
                raise ValueError(f"Changed frozen {arm} {target}")
    counts = {}
    for suite in ("progress", "storage", "attachment"):
        log = (raw / "validation" / (suite + ".log")).read_text()
        ran = re.findall(r"^\[==========\] (\d+) tests? from .* ran\.", log, re.M)
        passed = re.findall(r"^\[  PASSED  \] (\d+) tests?\.", log, re.M)
        if (
            len(passed) != 1
            or ran != passed
            or int(passed[0]) == 0
            or "[  FAILED  ]" in log
        ):
            raise ValueError("Incomplete correctness results: " + suite)
        counts[suite] = int(passed[0])
    return dict(
        cpu_pair=pair,
        model=re.search(
            r"^Model name:\s+(.+)$", (host / "lscpu.log").read_text(), re.M
        )[1],
        compiler=(host / "compiler.log").read_text().splitlines()[0],
        settings=manifest["settings"],
        correctness=counts,
        run=(raw / "workflow/run.txt").read_text().strip(),
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path, help="PR's src/recorded_progress.cpp")
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--candidate-header", type=Path, help="Shared byte helper in the inlined build"
    )
    args = parser.parse_args()
    study = args.reference / "benchmarks/results/required-progress-publication"
    sys.path.insert(0, str(study))
    import ops
    import consumer_intervals
    import render_transport
    import transport

    provenance = check_evidence(args.raw, args.reference, args.candidate, transport)
    if args.candidate_header:
        baseline_header = args.reference / "include/angaria/detail/byte_operations.h"
        for arm, header in (
            ("baseline", baseline_header),
            ("candidate", args.candidate_header),
        ):
            if (
                args.raw / "builds" / arm / "byte_operations.h"
            ).read_bytes() != header.read_bytes():
                raise ValueError(f"{arm} shared helper differs from the measured build")
    transport.verify(args.raw / "transport")
    result = dict(
        host=provenance,
        transport=render_transport.aggregate(args.raw / "transport"),
        operations=ops.summarize(args.raw / "ops"),
        service_intervals=consumer_intervals.measure(args.raw / "transport"),
    )
    args.output.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
