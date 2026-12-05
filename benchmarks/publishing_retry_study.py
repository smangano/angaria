#!/usr/bin/env python3
"""Collect and strictly reconstruct the same-process Publishing retry study."""

import argparse
import csv
from datetime import datetime, timezone
from itertools import permutations
import math
from pathlib import Path
import platform
import statistics
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from producer_log_append_study import load_json, require, sha256, write_json

FORMAT = "angaria-publishing-retry-cost-v1"
LANES = ("baseline_direct", "candidate_direct", "candidate_retry")
MODES = ("required", "none")
TIMINGS = ("initial_publish_ns", "blocked_probe_ns", "completion_call_ns",
           "verified_delivery_ns", "verified_completion_ns", "known_probe_ns")
COLUMNS = ("sample", "publish_offset_ns", *TIMINGS)
WARMUP = 128


def plan(payloads, repetitions):
    cases = [(payload, ack) for payload in payloads for ack in MODES]
    orders = tuple(permutations(LANES))
    requests = []
    for index in range(repetitions):
        for offset in range(len(cases)):
            case = (index + offset) % len(cases)
            payload, ack = cases[case]
            for position, lane in enumerate(orders[(index + case) % len(orders)], 1):
                requests.append(dict(attempt=len(requests) + 1, round=index + 1, position=position,
                                     payload_bytes=payload, acknowledgment=ack, lane=lane))
    return requests


def attempt_path(root, request):
    return root / f"{request['attempt']:03d}"


def run_attempt(options, request):
    lane = request["lane"]
    worker = options.baseline if lane == "baseline_direct" else options.candidate
    mode = "retry" if lane == "candidate_retry" else "direct"
    return execute_attempt(attempt_path(options.output, request), request, worker, mode,
                           options.samples, options.cpu, options.timeout)


def execute_attempt(directory, request, worker, mode, samples, cpu, timeout):
    directory.mkdir()
    with tempfile.TemporaryDirectory(prefix="angaria-retry-") as scratch:
        command = [str(worker), mode, request["acknowledgment"], str(request["payload_bytes"]),
                   str(samples), str(Path(scratch) / "session"), str(directory / "samples.csv")]
        if cpu is not None:
            command[:0] = ["taskset", "-c", str(cpu)]
        write_json(directory / "request.json", {"request": request, "command": command})
        with (directory / "stdout.txt").open("w") as stdout, (directory / "stderr.txt").open("w") as stderr:
            try:
                process = subprocess.run(command, stdout=stdout, stderr=stderr, timeout=timeout, check=False)
                result = dict(return_code=process.returncode, timed_out=False)
            except subprocess.TimeoutExpired:
                result = dict(return_code=None, timed_out=True)
            except OSError as error:
                result = dict(return_code=None, timed_out=False, launch_error=str(error))
        write_json(directory / "result.json", result)
        return result


def aligned_size(size):
    return ((size + 63) // 64) * 64


def latency(values):
    ordered = sorted(values)
    return {f"p{point}_ns": ordered[math.ceil(len(values) * point / 100) - 1] for point in (50, 99)}


def read_attempt(root, manifest, request):
    directory = attempt_path(root, request)
    require(load_json((directory / "request.json").read_text())["request"] == request,
            f"{directory}: attempt request mismatch")
    lane = request["lane"]
    version = manifest["builds"]["baseline" if lane == "baseline_direct" else "candidate"]["version"]
    mode = "retry" if lane == "candidate_retry" else "direct"
    return verify_attempt(directory, request, manifest["samples"], version, mode)


def verify_attempt(directory, request, count, version, mode, payload_lengths=None):
    result = load_json((directory / "result.json").read_text())
    require(result == dict(return_code=0, timed_out=False), f"{directory}: attempt failed: {result}")
    metadata = load_json((directory / "stdout.txt").read_text())
    payload = request["payload_bytes"]
    retry = mode.endswith("retry")
    # Native encoding is independently expected to use two 128+2*32-byte
    # initial headers and one 128+32-byte completion header per cycle. The
    # retry completion adds no payload and every record aligns to 64 bytes.
    widths = payload_lengths or (payload,)
    cycle_sizes = [2 * aligned_size(192 + width) + aligned_size(160 + (0 if retry else width)) for width in widths]
    periods, remaining = divmod(count + WARMUP, len(cycle_sizes))
    committed_bytes = periods * sum(cycle_sizes) + sum(cycle_sizes[:remaining])
    expected = dict(framework=version, mode=mode,
                    acknowledgment=request["acknowledgment"], payload_bytes=payload, warmup_cycles=WARMUP,
                    verified_logical=count, verified_measured_deliveries=4 * count,
                    committed_bytes=committed_bytes, record_count=3 * (count + WARMUP))
    for name, value in expected.items():
        require(metadata[name] == value, f"{directory}: invalid {name}: {metadata[name]}, expected {value}")
    for name in ("measured_ns", "logfull_call_ns", "replacement_reopen_ns"):
        require(type(metadata[name]) is int and metadata[name] > 0, f"{directory}: invalid {name}")
    timings = (*TIMINGS, "two_route_publish_ns") if payload_lengths else TIMINGS
    columns = (*COLUMNS, "two_route_publish_ns") if payload_lengths else COLUMNS
    values = {name: [] for name in timings}
    previous_completion = 0
    with (directory / "samples.csv").open(newline="") as source:
        reader = csv.DictReader(source)
        require(tuple(reader.fieldnames or ()) == columns, f"{directory}: sample columns mismatch")
        total = 0
        for total, row in enumerate(reader, 1):
            require(row.keys() == set(columns), f"{directory}: malformed sample row")
            sample = {name: int(value) for name, value in row.items()}
            require(sample["sample"] == total and all(value >= 0 for value in sample.values()),
                    f"{directory}: missing or invalid sample")
            offset = sample["publish_offset_ns"]
            delivery = sample["verified_delivery_ns"]
            completion = sample["verified_completion_ns"]
            calls = sum(sample[name] for name in ("initial_publish_ns", "blocked_probe_ns", "completion_call_ns"))
            require(previous_completion + sample.get("two_route_publish_ns", 0) <= offset and
                    calls <= delivery <= completion and
                    offset + completion + sample["known_probe_ns"] <= metadata["measured_ns"],
                    f"{directory}: inconsistent timing bounds")
            previous_completion = offset + completion + sample["known_probe_ns"]
            for name in timings:
                values[name].append(sample[name])
        require(total == count, f"{directory}: incomplete measured sample population")
    measurements = {name: latency(samples) for name, samples in values.items()}
    measurements.update(logfull_call_ns=metadata["logfull_call_ns"], replacement_reopen_ns=metadata["replacement_reopen_ns"],
                        completed_cycles_per_second=count * 1_000_000_000 / metadata["measured_ns"],
                        committed_bytes_per_cycle=committed_bytes / (count + WARMUP) if payload_lengths else cycle_sizes[0])
    return measurements


def summarize(root, manifest):
    requested = plan(manifest["payloads"], manifest["repetitions"])
    actual = {int(child.name) for child in root.iterdir() if child.is_dir() and child.name.isdecimal()}
    require(actual == set(range(1, len(requested) + 1)), "Attempt directories differ from the declared matrix")
    result = {}
    for request in requested:
        case = f"{request['payload_bytes']}-{request['acknowledgment']}"
        by_round = result.setdefault(case, {})
        by_round.setdefault(request["round"], {})[request["lane"]] = read_attempt(root, manifest, request)
    summaries = {}
    for case, rounds in result.items():
        group = {"lanes": {}, "paired_median_change_percent": {}}
        metrics = next(iter(rounds.values()))[LANES[0]]
        for lane in LANES:
            lane_rows = [row[lane] for row in rounds.values()]
            group["lanes"][lane] = {
                metric: {name: statistics.median(row[metric][name] for row in lane_rows) for name in value}
                if isinstance(value, dict) else statistics.median(row[metric] for row in lane_rows)
                for metric, value in metrics.items()
            }
        for control, candidate in ((LANES[0], LANES[1]), (LANES[1], LANES[2])):
            paired = group["paired_median_change_percent"].setdefault(f"{candidate}_vs_{control}", {})
            for metric in ("completed_cycles_per_second", "replacement_reopen_ns", "logfull_call_ns"):
                paired[metric] = statistics.median(
                    100 * (row[candidate][metric] / row[control][metric] - 1) for row in rounds.values())
            for metric in ("initial_publish_ns", "verified_delivery_ns", "verified_completion_ns"):
                paired[metric] = {}
                for quantile in ("p50_ns", "p99_ns"):
                    pairs = [(row[control][metric][quantile], row[candidate][metric][quantile]) for row in rounds.values()]
                    paired[metric][quantile] = (statistics.median(100 * (right / left - 1) for left, right in pairs)
                                                 if all(left > 0 for left, _ in pairs) else None)
        summaries[case] = group
    return dict(format=FORMAT, cases=summaries, attempts=len(requested))


def collect(options):
    options.output = options.output.resolve()
    options.baseline = options.baseline.resolve()
    options.candidate = options.candidate.resolve()
    require(1 <= options.samples <= 16384 and options.repetitions >= 1 and options.timeout >= 1,
            "Invalid sample, repetition or timeout budget")
    require(len(set(options.payloads)) == len(options.payloads) and
            all(size in (64, 256, 1024) for size in options.payloads), "Expected distinct standard payload sizes")
    require((options.cpu is None or options.cpu >= 0) and
            all(len(revision) == 40 and set(revision) <= set("0123456789abcdef")
                for revision in (options.baseline_commit, options.candidate_commit)), "Invalid CPU or source revision")
    options.output.mkdir(parents=True)
    runs = plan(options.payloads, options.repetitions)
    builds = {name: dict(binary=str(path), sha256=sha256(path), commit=commit, version=version)
              for name, path, commit, version in (
                  ("baseline", options.baseline, options.baseline_commit, options.baseline_version),
                  ("candidate", options.candidate, options.candidate_commit, options.candidate_version))}
    manifest = dict(format=FORMAT, host_label=options.host_label, uname=platform.uname()._asdict(),
                    start_utc=datetime.now(timezone.utc).isoformat(), builds=builds, samples=options.samples,
                    repetitions=options.repetitions, payloads=options.payloads, cpu=options.cpu,
                    timeout_seconds=options.timeout, attempts=len(runs))
    write_json(options.output / "manifest.json", manifest)
    failures = []
    for request in runs:
        result = run_attempt(options, request)
        if result["return_code"] != 0:
            failures.append(request["attempt"])
    write_json(options.output / "failures.json", failures)
    require(not failures, f"{len(failures)} attempts failed; original evidence remains at {options.output}")
    verify(options.output)


def verify(path):
    manifest = load_json((path / "manifest.json").read_text())
    require(manifest["format"] == FORMAT and not load_json((path / "failures.json").read_text()),
            "Invalid study manifest or failed attempts")
    summary = summarize(path, manifest)
    require(summary["attempts"] == manifest["attempts"], "Summary disagrees with declared attempt count")
    summary_path = path / "summary.json"
    if summary_path.exists():
        require(load_json(summary_path.read_text()) == summary, "Stored summary differs from raw reconstruction")
    else:
        write_json(summary_path, summary)
    print(f"Verified {summary['attempts']} attempts in {path}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    collection = sub.add_parser("collect")
    collection.add_argument("baseline", type=Path)
    collection.add_argument("candidate", type=Path)
    collection.add_argument("output", type=Path)
    collection.add_argument("--baseline-commit", required=True)
    collection.add_argument("--candidate-commit", required=True)
    collection.add_argument("--baseline-version", default="0.6.4")
    collection.add_argument("--candidate-version", default="0.6.5")
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--cpu", type=int)
    collection.add_argument("--payloads", type=int, nargs="+", default=(64, 256, 1024))
    collection.add_argument("--samples", type=int, default=12000)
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
