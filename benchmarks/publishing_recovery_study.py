#!/usr/bin/env python3
"""Pair uninterrupted and independent-process Publishing recovery, then replay the raw measurements."""

import argparse
import csv
from datetime import datetime, timezone
from itertools import product
import math
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from producer_log_append_study import load_json, require, sha256, write_json

FORMAT = "angaria-publishing-recovery-v1"
PROFILES = ("all", "retry")
MODES = ("uninterrupted", "replacement")
COLUMNS = ("sample", "pending_age_ns", "recovery_to_delivery_ns", "catch_up_to_delivery_ns", "catch_up_to_ack_ns")
TIMINGS = ("writer_reopen_ns", "status_ns", "transition_ns", "catch_up_ns")
RAW_FILES = ("request.json", "result.json", "stdout.txt", "stderr.txt", "samples.csv")


def plan(payloads, histories, repetitions, builds):
    cases = list(product(PROFILES, payloads, histories))
    lanes = list(product(builds, MODES))
    attempts = []
    for round_index in range(repetitions):
        for offset in range(len(cases)):
            case = (offset + round_index) % len(cases)
            profile, payload, history = cases[case]
            for position in range(len(lanes)):
                build, mode = lanes[(position + round_index + case) % len(lanes)]
                attempts.append(dict(attempt=len(attempts) + 1, round=round_index + 1, position=position + 1,
                                     profile=profile, payload_bytes=payload, history=history, build=build, mode=mode))
    return attempts


def read_json(path):
    return load_json(path.read_text(encoding="utf-8"))


def attempt_path(root, request):
    return root / f"{request['attempt']:03d}"


def run_attempt(options, request, binary):
    directory = attempt_path(options.output, request)
    directory.mkdir()
    with tempfile.TemporaryDirectory(prefix="angaria-recovery-") as temporary:
        argv = [str(binary), request["profile"], str(request["payload_bytes"]), str(request["history"]),
                str(options.backlog), request["mode"], str(Path(temporary) / "session"), str(directory / "samples.csv")]
        if options.cpus:
            argv[:0] = ["taskset", "-c", options.cpus]
        write_json(directory / "request.json", {"request": request, "command": argv})
        with (directory / "stdout.txt").open("w") as output, (directory / "stderr.txt").open("w") as error:
            try:
                process = subprocess.run(argv, stdout=output, stderr=error, check=False, timeout=options.timeout)
                result = dict(return_code=process.returncode, timed_out=False)
            except subprocess.TimeoutExpired:
                result = dict(return_code=None, timed_out=True)
            except OSError as failure:
                result = dict(return_code=None, timed_out=False, launch_error=str(failure))
        write_json(directory / "result.json", result)
    return result, {name: sha256(directory / name) for name in RAW_FILES if (directory / name).is_file()}


def align(size):
    return ((size + 63) // 64) * 64


def percentile(values, point):
    return sorted(values)[math.ceil(len(values) * point / 100) - 1]


def read_attempt(root, manifest, request):
    directory = attempt_path(root, request)
    checksums = {name: sha256(directory / name) for name in RAW_FILES}
    require(manifest["raw_sha256"][directory.name] == checksums, f"{directory}: attempt checksum mismatch")
    require(read_json(directory / "request.json")["request"] == request, f"{directory}: request mismatch")
    require(read_json(directory / "result.json") == dict(return_code=0, timed_out=False),
            f"{directory}: unsuccessful attempt")
    raw = read_json(directory / "stdout.txt")
    build = manifest["builds"][request["build"]]
    profile, mode = request["profile"], request["mode"]
    history, payload = request["history"], request["payload_bytes"]
    backlog = manifest["backlog"]
    retry = profile == "retry"
    logical = history + backlog
    initial_bytes = align(128 + 2 * 32 + payload)
    retry_bytes = align(128 + 32)
    filler_bytes = align(128 + 32 + payload)
    expected = dict(framework=build["version"], profile=profile, mode=mode, history=history, payload_bytes=payload,
                    backlog=backlog, verified_logical=backlog, verified_deliveries=2 * backlog,
                    verified_fillers=backlog if retry else 0,
                    record_count=logical * (3 if retry else 1) + 1,
                    committed_bytes=(logical + 1) * initial_bytes + (logical * (retry_bytes + filler_bytes) if retry else 0))
    for key, value in expected.items():
        require(raw[key] == value, f"{directory}: mismatched {key}")
    timing_fields = (*TIMINGS, "setup_after_ready_ns", "clock_resolution_ns")
    require(all(type(raw[key]) is int and raw[key] >= 0 for key in timing_fields),
            f"{directory}: invalid timing")
    require(raw["transition_ns"] > 0 and raw["catch_up_ns"] > 0 and raw["clock_resolution_ns"] > 0 and
            raw["writer_reopen_ns"] + raw["status_ns"] <= raw["transition_ns"],
            f"{directory}: invalid phase bounds")
    prior, active = raw["prior_incarnation"], raw["active_incarnation"]
    require(type(prior) is int and type(active) is int and prior > 0, f"{directory}: invalid owner identity")
    require((active > prior and raw["writer_reopen_ns"] > 0) if mode == "replacement" else
            (active == prior and raw["writer_reopen_ns"] == 0), f"{directory}: incorrect recovery claim")
    latencies = dict(queued_to_delivery_ns=[], recovery_to_delivery_ns=[], catch_up_to_delivery_ns=[], catch_up_to_ack_ns=[])
    with (directory / "samples.csv").open(newline="") as source:
        reader = csv.DictReader(source)
        require(tuple(reader.fieldnames or ()) == COLUMNS, f"{directory}: source sample columns differ")
        previous_ack = 0
        previous_age = None
        count = 0
        for count, row in enumerate(reader, 1):
            require(row.keys() == set(COLUMNS), f"{directory}: malformed sample row")
            sample, age, recovery, delivery, ack = (int(row[key]) for key in COLUMNS)
            require(sample == count and age >= 0 and
                    (previous_age is None or age <= previous_age) and
                    0 <= previous_ack <= delivery <= ack <= raw["catch_up_ns"] and
                    recovery == raw["transition_ns"] + raw["setup_after_ready_ns"] + delivery,
                    f"{directory}: invalid sample or phase order")
            previous_ack = ack
            previous_age = age
            for key, value in zip(latencies, (age + recovery, recovery, delivery, ack), strict=True):
                latencies[key].append(value)
        require(count == backlog, f"{directory}: incomplete verified sample population")
    values = {key: raw[key] for key in TIMINGS}
    values.update({name + "_p99": percentile(rows, 99) for name, rows in latencies.items()})
    values["completed_catch_up_per_second"] = backlog * 1_000_000_000 / raw["catch_up_ns"]
    values["completed_from_transition_per_second"] = backlog * 1_000_000_000 / (
        raw["transition_ns"] + raw["setup_after_ready_ns"] + raw["catch_up_ns"])
    return values


def stat(rows):
    return dict(median=statistics.median(rows), min=min(rows), max=max(rows))


def summarize(root, manifest):
    builds = tuple(manifest["build_order"])
    attempts = plan(manifest["payloads"], manifest["histories"], manifest["repetitions"], builds)
    require({int(child.name) for child in root.iterdir() if child.is_dir() and child.name.isdecimal()} ==
            set(range(1, len(attempts) + 1)), "Attempt directories differ from the declared matrix")
    cases = {}
    for request in attempts:
        key = f"{request['profile']}-{request['payload_bytes']}-{request['history']}"
        lane = request["build"] + "_" + request["mode"]
        rounds = cases.setdefault(key, {})
        rounds.setdefault(request["round"], {})[lane] = read_attempt(root, manifest, request)
    comparisons = [("candidate_replacement", "candidate_uninterrupted")]
    if "baseline" in builds:
        comparisons.extend((f"candidate_{mode}", f"baseline_{mode}") for mode in MODES)
    summaries = {}
    for case, by_round in cases.items():
        rounds = list(by_round.values())
        metrics = tuple(next(iter(rounds[0].values())))
        lanes = {lane: {key: stat([row[lane][key] for row in rounds]) for key in metrics} for lane in rounds[0]}
        paired = {}
        for right, left in comparisons:
            pair = {}
            for metric in metrics:
                measures = [(row[left][metric], row[right][metric]) for row in rounds]
                pair[metric] = (stat([(after / before - 1) * 100 for before, after in measures])
                                if all(before > 0 for before, _ in measures) else None)
            paired[f"{right}_vs_{left}"] = pair
        summaries[case] = dict(lanes=lanes, paired_change_percent=paired)
    return dict(format=FORMAT, attempts=len(attempts), cases=summaries)


def collect(options):
    options.output = options.output.resolve()
    require(options.repetitions > 0 and options.timeout > 0 and 2 <= options.backlog <= 512,
            "Provide a positive repeat count and timeout, and a 2–512-message backlog")
    require(all(options.backlog <= history <= 8192 and history % options.backlog == 0
                for history in options.histories) and len(options.histories) == len(set(options.histories)) and
            all(32 <= width <= 1024 and width % 8 == 0 for width in options.payloads) and
            len(options.payloads) == len(set(options.payloads)), "Invalid or repeated history or payload size")
    binaries = {}
    commits = {}
    versions = {}
    if options.baseline:
        require(options.baseline_commit and options.baseline_version, "Provide baseline source and framework version")
        binaries["baseline"] = options.baseline.resolve()
        commits["baseline"] = options.baseline_commit
        versions["baseline"] = options.baseline_version
    binaries["candidate"] = options.candidate.resolve()
    commits["candidate"] = options.candidate_commit
    versions["candidate"] = options.candidate_version
    builds = {label: dict(commit=commits[label], version=versions[label], binary=str(binary), sha256=sha256(binary))
              for label, binary in binaries.items()}
    options.output.mkdir()
    attempts = plan(options.payloads, options.histories, options.repetitions, tuple(builds))
    manifest = dict(format=FORMAT, host_label=options.host_label, uname=platform.uname()._asdict(),
                    start_utc=datetime.now(timezone.utc).isoformat(), cpus=options.cpus,
                    payloads=options.payloads, histories=options.histories, repetitions=options.repetitions,
                    backlog=options.backlog, timeout=options.timeout, attempts=len(attempts), builds=builds,
                    build_order=list(builds), raw_sha256={}, failures=[])
    write_json(options.output / "manifest.json", manifest)
    for request in attempts:
        result, checksums = run_attempt(options, request, binaries[request["build"]])
        manifest["raw_sha256"][attempt_path(options.output, request).name] = checksums
        if result != dict(return_code=0, timed_out=False):
            manifest["failures"].append(dict(request=request, result=result))
        print(f"Attempt {request['attempt']}/{len(attempts)} {request['build']} {request['mode']}: {result}", flush=True)
    for label, binary in binaries.items():
        builds[label]["final_sha256"] = sha256(binary)
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(options.output / "manifest.json", manifest)
    verify(options.output)


def verify(output):
    manifest = read_json(output / "manifest.json")
    require(manifest["format"] == FORMAT and not manifest["failures"], "Invalid or failed recovery study")
    require(all(build["sha256"] == build["final_sha256"] for build in manifest["builds"].values()),
            "Benchmark binary changed during the study")
    result = summarize(output, manifest)
    require(result["attempts"] == manifest["attempts"], "Measured attempt count differs from plan")
    summary = output / "summary.json"
    if summary.exists():
        require(read_json(summary) == result, "Stored summary differs from raw reconstruction")
    else:
        write_json(summary, result)
    print(f"Verified {result['attempts']} attempts in {output}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    collection = sub.add_parser("collect")
    collection.add_argument("candidate", type=Path)
    collection.add_argument("output", type=Path)
    collection.add_argument("--candidate-commit", required=True)
    collection.add_argument("--candidate-version", default="0.6.6")
    collection.add_argument("--baseline", type=Path)
    collection.add_argument("--baseline-commit")
    collection.add_argument("--baseline-version", default="0.6.5")
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--cpus")
    collection.add_argument("--payloads", type=int, nargs="+", default=(64, 256))
    collection.add_argument("--histories", type=int, nargs="+", default=(512, 4096))
    collection.add_argument("--backlog", type=int, default=128)
    collection.add_argument("--repetitions", type=int, default=6)
    collection.add_argument("--timeout", type=int, default=30)
    verification = sub.add_parser("verify")
    verification.add_argument("output", type=Path)
    options = parser.parse_args()
    if options.command == "collect":
        collect(options)
    else:
        verify(options.output)


if __name__ == "__main__":
    main()
