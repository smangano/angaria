#!/usr/bin/env python3
"""Collect and replay matched local compound Binary payload codec costs."""

import argparse
from pathlib import Path
from statistics import median
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import loss_study as loss


BASELINE = "224c52675b3e99e1b61beb00f94b6b6b0e755049"
VERSIONS = {"baseline": "0.9.2", "candidate": "0.9.3"}
LANES = (
    ("baseline-words", "baseline", "words"),
    ("candidate-words", "candidate", "words"),
    ("baseline-logical", "baseline", "logical"),
    ("candidate-logical", "candidate", "logical"),
    ("candidate-words-112", "candidate", "words-112"),
    ("candidate-compound", "candidate", "compound"),
)
GEOMETRY = {"words": (8, 64), "logical": (10, 64), "words-112": (14, 112), "compound": (3, 112)}
# FNV-1a fingerprints of the known little-endian fixture bytes. These are
# calculated independently of Angaria's encoders for the four workload values.
FINGERPRINTS = {"words": 7685804112413988325, "logical": 4078136793019778702,
                "words-112": 1564293795102176100, "compound": 400816416566428045}
OPERATIONS = ("encode_into", "decode", "validate")
ITERATIONS = 1000000
WARMUP = 50000


def plan():
    attempts = []
    # Rotate paired fixture groups, and reverse the lane order across rounds.
    # The three operation orders also appear equally often in each lane.
    for index in range(9):
        first = 2 * (index % 3)
        order = LANES[first:] + LANES[:first]
        if index % 2:
            order = tuple(reversed(order))
        for lane, revision, workload in order:
            attempts.append(dict(number=len(attempts) + 1, round=index + 1,
                                 lane=lane, revision=revision, workload=workload, rotation=index % 3))
    return attempts


def source_identity(source):
    commit = subprocess.check_output(("git", "-C", source, "rev-parse", "HEAD"), text=True).strip()
    status = subprocess.check_output(("git", "-C", source, "status", "--porcelain", "--untracked-files=no"),
                                     text=True)
    loss.require(not status, "Use clean pinned checkouts")
    return dict(commit=commit, version=(source / "VERSION").read_text().strip())


def command(attempt, binaries, cpu):
    invocation = [str(binaries[attempt["revision"]]), attempt["workload"], str(ITERATIONS),
                  str(attempt["rotation"])]
    return invocation if cpu is None else ["taskset", "-c", str(cpu), *invocation]


def check_builds(builds, candidate_commit):
    loss.require(builds["baseline"]["commit"] == BASELINE, "Unexpected baseline commit")
    loss.require(builds["candidate"]["commit"] == candidate_commit, "Unexpected candidate commit")
    loss.require({side: build["version"] for side, build in builds.items()} == VERSIONS, "Unexpected versions")
    loss.require(builds["baseline"]["driver_sha256"] == builds["candidate"]["driver_sha256"],
                 "Runner source differs between the two builds")


def collect(options):
    options.output.mkdir()
    binaries = {revision: getattr(options, revision).resolve(strict=True) for revision in VERSIONS}
    sources = {revision: getattr(options, revision + "_source").resolve(strict=True) for revision in VERSIONS}
    driver_sha256 = loss.sha256(sources["candidate"] / "benchmarks/compound_codec_cost.cpp")
    builds = {
        revision: dict(**source_identity(sources[revision]), binary=str(binary),
                       binary_sha256=loss.sha256(binary), driver_sha256=driver_sha256)
        for revision, binary in binaries.items()
    }
    check_builds(builds, options.commit)
    manifest = dict(format=1, host=options.host, cpu=options.cpu, builds=builds, attempts=plan())
    loss.write_json(options.output / "manifest.json", manifest)
    failures = []
    for attempt in manifest["attempts"]:
        directory = options.output / f"{attempt['number']:02}"
        directory.mkdir()
        argv = command(attempt, binaries, options.cpu)
        print(f"{attempt['number']}/{len(manifest['attempts'])} {attempt['lane']}", flush=True)
        loss.write_json(directory / "command.json", {"argv": argv})
        try:
            with (directory / "stdout.json").open("x") as stdout, (directory / "stderr.log").open("x") as stderr:
                result = subprocess.run(argv, stdout=stdout, stderr=stderr, timeout=120)
            loss.write_json(directory / "result.json", {"returncode": result.returncode})
            loss.require(result.returncode == 0, f"Child exited {result.returncode}")
        except Exception:
            diagnostic = traceback.format_exc()
            (directory / "failure.txt").write_text(diagnostic)
            print(diagnostic, file=sys.stderr)
            failures.append(attempt["number"])
    for revision, binary in binaries.items():
        loss.require(loss.sha256(binary) == builds[revision]["binary_sha256"], "Binary changed during timing")
    loss.require(not failures, f"Attempts failed and remain retained: {failures}")


def distribution(values):
    return {"median": median(values), "minimum": min(values), "maximum": max(values), "attempts": values}


def read_json(path):
    return loss.load_json(path.read_text())


def verify(options):
    manifest = read_json(options.evidence / "manifest.json")
    loss.require(manifest["format"] == 1 and manifest["attempts"] == plan(), "Plan differs")
    builds = manifest["builds"]
    check_builds(builds, options.commit)
    binaries = {revision: build["binary"] for revision, build in builds.items()}
    value_sizes = {}
    raw = {lane: {op: [] for op in OPERATIONS} for lane, _, _ in LANES}
    for attempt in manifest["attempts"]:
        directory = options.evidence / f"{attempt['number']:02}"
        loss.require(not (directory / "failure.txt").exists(), "A failed attempt remains in this cohort")
        loss.require((directory / "stderr.log").is_file(), "Missing original stderr")
        loss.require(read_json(directory / "result.json") == {"returncode": 0}, "Child exit failed")
        loss.require(read_json(directory / "command.json") == {"argv": command(attempt, binaries, manifest["cpu"])},
                     "Command differs from plan")
        row = read_json(directory / "stdout.json")
        revision = attempt["revision"]
        workload = attempt["workload"]
        loss.require(row["version"] == VERSIONS[revision] and row["workload"] == workload, "Wrong build or fixture")
        loss.require((row["fields"], row["payload_bytes"]) == GEOMETRY[workload], "Wrong fixture geometry")
        loss.require(row["operations"] == ITERATIONS and row["warmups"] == WARMUP and
                     row["rotation"] == attempt["rotation"], "Unexpected operation population or order")
        loss.require(row["fingerprint"] == FINGERPRINTS[workload], "Fixture bytes changed")
        loss.require(row["value_bytes"] == value_sizes.setdefault(revision, row["value_bytes"]),
                     "Value representation changed during cohort")
        elapsed = row["elapsed_ns"]
        loss.require(set(elapsed) == set(OPERATIONS) and all(type(x) is int and x > 0 for x in elapsed.values()),
                     "Unexpected operation timings")
        for op in OPERATIONS:
            raw[attempt["lane"]][op].append(elapsed[op] / ITERATIONS)
    lanes = {lane: {op: distribution(values) for op, values in results.items()} for lane, results in raw.items()}
    pairs = (("candidate-words", "baseline-words"), ("candidate-logical", "baseline-logical"),
             ("candidate-compound", "candidate-words-112"))
    paired = {
        f"{test}_vs_{control}": {
            op: distribution([(new / old - 1) * 100 for new, old in zip(raw[test][op], raw[control][op])])
            for op in OPERATIONS
        }
        for test, control in pairs
    }
    loss.write_json(options.output, dict(host=manifest["host"], attempts=len(manifest["attempts"]),
                                        cpu=manifest["cpu"], fixture_fingerprints=FINGERPRINTS,
                                        payload_value_bytes=value_sizes, nanoseconds_per_operation=lanes,
                                        paired_percent=paired))
    print(f"Verified {len(manifest['attempts'])} original compound codec cost attempts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    collecting = modes.add_parser("collect")
    for revision in VERSIONS:
        collecting.add_argument("--" + revision, type=Path, required=True)
        collecting.add_argument("--" + revision + "-source", type=Path, required=True)
    collecting.add_argument("--host", required=True)
    collecting.add_argument("--cpu", type=int)
    checking = modes.add_parser("verify")
    checking.add_argument("evidence", type=Path)
    for mode in (collecting, checking):
        mode.add_argument("--commit", required=True)
        mode.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    if options.mode == "collect":
        collect(options)
    else:
        verify(options)


if __name__ == "__main__":
    main()
