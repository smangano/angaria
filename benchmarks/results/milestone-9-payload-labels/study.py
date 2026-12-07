#!/usr/bin/env python3
"""Compare mixed-length recorded delivery with and without explicit labels."""

import argparse
from pathlib import Path
from statistics import median
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

import bounded_byte_study as bounded
import loss_study as loss


CASE = {"inputs": 1, "messages": 8192, "warmup": 512, "ring_slots": 64, "consumer_delay_ms": 0,
        "payload_bytes": 1024, "payload_schedule": "mixed", "budget_ms": 60000, "nanomsg_topology": "separate"}
LANES = (
    ("baseline-opaque", "baseline", "recover-none", None),
    ("candidate-opaque", "candidate", "recover-none", None),
    ("fix-tag-value", "candidate", "recover-none", "fix_tag_value"),
    ("sbe", "candidate", "recover-none", "sbe"),
    ("nanomsg", "candidate", "nanomsg", None),
)
BASELINE = "506fe3f92ae038325bfb50965675838c4a4e0e49"
CANDIDATE_VERSION = "0.9.1"


def plan():
    attempts = []
    for round_index in range(len(LANES)):
        order = LANES[round_index:] + LANES[:round_index]
        for lane, revision, profile, label in order:
            workload = dict(CASE)
            if label:
                workload["bounded_format"] = label
            attempts.append(dict(attempt=len(attempts) + 1, round=round_index + 1, lane=lane,
                                 revision=revision, profile=profile, workload=workload))
    return attempts


def identity(source, binary):
    commit = subprocess.check_output(("git", "-C", str(source), "rev-parse", "HEAD"), text=True).strip()
    status = subprocess.check_output(("git", "-C", str(source), "status", "--porcelain", "--untracked-files=no"),
                                     text=True)
    loss.require(not status, "Use a clean pinned checkout")
    return dict(commit=commit, version=(source / "VERSION").read_text().strip(),
                binary=str(binary), binary_sha256=loss.sha256(binary),
                source_sha256=loss.sha256(source / "benchmarks/loss_comparison.cpp"))


def collect(options):
    options.output.mkdir()
    builds = {side: identity(getattr(options, side + "_source").resolve(strict=True),
                             getattr(options, side).resolve(strict=True))
              for side in ("baseline", "candidate")}
    loss.require(builds["baseline"]["commit"] == BASELINE and builds["baseline"]["version"] == "0.8.7" and
                 builds["candidate"]["version"] == CANDIDATE_VERSION, "Unexpected baseline or candidate source")
    cpu_pair = tuple(options.cpus) if options.cpus else None
    manifest = dict(format=1, host=options.host, builds=builds, attempts=plan(), cpus=options.cpus)
    loss.write_json(options.output / "manifest.json", manifest)
    failures = []
    for trial in manifest["attempts"]:
        attempt = options.output / f"{trial['attempt']:02d}"
        attempt.mkdir()
        print(f"{trial['attempt']}/{len(manifest['attempts'])} {trial['lane']}", flush=True)
        try:
            loss.execute(Path(builds[trial["revision"]]["binary"]), trial, trial["workload"], attempt, 90, 100,
                         cpu_pair, retain_log_header=True)
        except Exception:
            diagnostic = traceback.format_exc()
            (attempt / "failure.txt").write_text(diagnostic)
            print(diagnostic, file=sys.stderr)
            failures.append(trial["attempt"])
    for build in builds.values():
        loss.require(loss.sha256(Path(build["binary"])) == build["binary_sha256"], "Binary changed between runs")
    loss.require(not failures, f"Attempts failed and remain retained: {failures}")


def distribution(values):
    return dict(median=median(values), minimum=min(values), maximum=max(values), attempts=values)


def verify(options):
    manifest = loss.load_json((options.evidence / "manifest.json").read_text())
    loss.require(manifest["format"] == 1 and manifest["attempts"] == plan(), "Benchmark plan differs")
    builds = manifest["builds"]
    loss.require(builds["baseline"]["commit"] == BASELINE and builds["baseline"]["version"] == "0.8.7" and
                 builds["candidate"]["commit"] == options.commit and
                 builds["candidate"]["version"] == CANDIDATE_VERSION,
                 "Unexpected measured revisions")
    measures = {trial[0]: [] for trial in LANES}
    for trial in manifest["attempts"]:
        directory = options.evidence / f"{trial['attempt']:02d}"
        loss.require(not (directory / "failure.txt").exists(), "A failed attempt remains in this cohort")
        case = trial["workload"]
        control = [loss.load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
        for worker in (item for item in control if item["kind"] == "start"):
            argv = worker["argv"]
            for key, value in case.items():
                flag = "--" + key.replace("_", "-")
                loss.require(argv.count(flag) == 1 and argv[argv.index(flag) + 1] == str(value),
                             f"Worker arguments differ for {flag}")
            loss.require(("--bounded-format" in argv) == ("bounded_format" in case), "Unexpected worker format")
        result = loss.validate_attempt(directory, trial, case, builds[trial["revision"]]["version"])
        native_bytes = bounded.log_bytes(directory, trial, loss.MIXED_PAYLOAD_LENGTHS)
        loss.require(result["delivered"] == CASE["messages"] and result["lost"] == 0,
                     "The verified message population changed")
        measures[trial["lane"]].append(dict(completed_per_second=result["delivered_per_second"],
                                            delivery_p99_ns=result["per_input"][0]["delivery_latency"]["p99_ns"],
                                            native_committed_bytes=native_bytes))
    summaries = {}
    for lane, results in measures.items():
        summaries[lane] = {key: distribution([row[key] for row in results])
                           for key in results[0] if results[0][key] is not None}
    loss.write_json(options.output, dict(host=manifest["host"], attempts=len(manifest["attempts"]), workload=CASE,
                                        cpus=manifest["cpus"], lanes=summaries))
    print(f"Verified {len(manifest['attempts'])} original mixed-length delivery attempts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="phase", required=True)
    collecting = commands.add_parser("collect")
    for side in ("baseline", "candidate"):
        collecting.add_argument("--" + side, type=Path, required=True)
        collecting.add_argument("--" + side + "-source", type=Path, required=True)
    collecting.add_argument("--host", required=True)
    collecting.add_argument("--cpus", nargs=2, type=int)
    collecting.add_argument("--output", type=Path, required=True)
    checking = commands.add_parser("verify")
    checking.add_argument("evidence", type=Path)
    checking.add_argument("--commit", required=True)
    checking.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    if options.phase == "collect":
        collect(options)
    else:
        verify(options)


if __name__ == "__main__":
    main()
