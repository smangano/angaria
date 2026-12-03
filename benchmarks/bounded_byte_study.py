#!/usr/bin/env python3
"""Collect and reconstruct matched direct and focused two-route byte workloads."""

import argparse
from datetime import datetime, timezone
import os
from pathlib import Path
import platform
import re
import statistics
import struct
import sys

sys.dont_write_bytecode = True
import loss_study as loss
import matched_input_study as matched
import publishing_retry_study as publishing

FORMAT = "angaria-bounded-byte-study-v1"
REVISIONS = ("baseline", "candidate")
PROFILES = ("required", "none")
TARGETS = {"direct": "angaria_loss_comparison", "publishing": "angaria_publishing_retry_cost"}
LENGTHS = loss.MIXED_PAYLOAD_LENGTHS
CASE_INPUTS = ("bounded_byte_study.py", "matched_input_study.py", "publishing_retry_study.py",
               *(Path(name).name for name in loss.SCRIPT_INPUTS))
require, load_json, write_json, sha256 = loss.require, loss.load_json, loss.write_json, loss.sha256


def cases(options):
    standard = dict(inputs=1, messages=options["messages"], warmup=options["warmup"], ring_slots=64,
                    consumer_delay_ms=0, budget_ms=60000, nanomsg_topology="separate")
    result = {}
    for acknowledgment in PROFILES:
        profile = "recover-" + acknowledgment
        result[f"fixed-direct-{acknowledgment}"] = dict(family="direct", lanes={
            revision: dict(revision=revision, profile=profile, workload=dict(standard, payload_bytes=64))
            for revision in REVISIONS})
        result[f"constant-256-direct-{acknowledgment}"] = dict(family="direct", lanes={
            "binary": dict(revision="candidate", profile=profile, workload=dict(standard, payload_bytes=256)),
            "bounded": dict(revision="candidate", profile=profile,
                            workload=dict(standard, payload_bytes=256, payload_schedule="constant"))})
        result[f"fixed-publishing-{acknowledgment}"] = dict(family="publishing", lanes={
            revision: dict(revision=revision, mode="direct", acknowledgment=acknowledgment, payload_bytes=64)
            for revision in REVISIONS})
        result[f"mixed-publishing-{acknowledgment}"] = dict(family="publishing", lanes={
            mode: dict(revision="candidate", mode="bounded-" + mode, acknowledgment=acknowledgment,
                       payload_bytes=LENGTHS[-1]) for mode in ("direct", "retry")})
    result["mixed-direct"] = dict(family="direct", lanes={
        lane: dict(revision="candidate", profile=profile,
                   workload=dict(standard, payload_bytes=LENGTHS[-1], payload_schedule="mixed"))
        for lane, profile in zip(("nanomsg", *PROFILES), ("nanomsg", "recover-required", "recover-none"))})
    return result


def plan(options):
    scenario = cases(options)
    names = list(scenario)
    attempts = []
    for index in range(options["rounds"]):
        ordered_cases = names if index % 2 == 0 else names[::-1]
        for name in ordered_cases:
            family, lanes = (scenario[name][key] for key in ("family", "lanes"))
            ordered_lanes = list(lanes)
            offset = index % len(lanes)
            for position, lane in enumerate(ordered_lanes[offset:] + ordered_lanes[:offset], 1):
                attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, position=position,
                                     case=name, family=family, lane=lane, **lanes[lane]))
    return scenario, attempts


def verify_options(options):
    require(type(options["rounds"]) is int and options["rounds"] in (1, 6, 12), "Use one smoke round or 6/12 rounds")
    require(type(options["messages"]) is int and 4096 <= options["messages"] <= 1048576 and
            type(options["warmup"]) is int and 0 < options["warmup"] <= 8192 and
            all(options[name] % len(LENGTHS) == 0 for name in ("messages", "warmup")),
            "Direct message populations must contain complete length cycles and at least 1,000 samples per length")
    require(type(options["samples"]) is int and 32 <= options["samples"] <= 16384 and
            options["samples"] % len(LENGTHS) == 0, "Invalid Publishing cycle count")
    require(type(options["lead_ms"]) is int and 0 < options["lead_ms"] < 500 and
            type(options["timeout"]) is int and options["timeout"] >= 60,
            "The control lead must fit the trial budget")
    cpu = options["cpu_pair"]
    require(cpu is None or (type(cpu) is list and len(cpu) == 2 and cpu[0] != cpu[1] and
                            all(type(core) is int and core >= 0 for core in cpu)), "Invalid distinct CPU pair")


def build_identity(options, revision):
    directory = getattr(options, revision).resolve(strict=True)
    source = getattr(options, revision + "_source").resolve(strict=True)
    version = (source / "VERSION").read_text().strip()
    commit = getattr(options, revision + "_commit")
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Require the full tested source commit")
    names = ("CMakeLists.txt", "VERSION", "benchmarks/loss_comparison.cpp", "benchmarks/publishing_retry_cost.cpp",
             "benchmarks/ipc_comparison_support.h", "benchmarks/bounded_payload_schedule.h")
    files = {name: sha256(source / name) for name in names if (source / name).is_file()}
    binaries = {family: dict(path=str(directory / target), sha256=sha256(directory / target))
                for family, target in TARGETS.items()}
    return dict(commit=commit, version=version, source_directory=str(source), source_sha256=files, binaries=binaries,
                cmake_cache_sha256=sha256(directory / "CMakeCache.txt"))


def binary_for(manifest, request):
    return Path(manifest["builds"][request["revision"]]["binaries"][request["family"]]["path"])


def attempt_path(root, request):
    return root / f"{request['attempt']:03d}"


def execute(root, manifest, request):
    options = manifest["options"]
    directory, binary = attempt_path(root, request), binary_for(manifest, request)
    if request["family"] == "publishing":
        cpu = options["cpu_pair"][0] if options["cpu_pair"] else None
        return publishing.execute_attempt(directory, request, binary, request["mode"], options["samples"], cpu,
                                          options["timeout"])
    directory.mkdir()
    write_json(directory / "request.json", {"request": request})
    try:
        loss.execute(binary, request, request["workload"], directory, options["timeout"],
                     options["lead_ms"], options["cpu_pair"], retain_log_header=True)
    except Exception as error:
        result = dict(return_code=1, error=str(error))
    else:
        result = dict(return_code=0)
    write_json(directory / "result.json", result)
    return result


def log_bytes(directory, request, lengths):
    header = directory / "producer-log-header.bin"
    if request["profile"] == "nanomsg":
        require(not header.exists(), "Unexpected native log on the nanomsg lane")
        return None
    data = header.read_bytes()
    require(len(data) == 4096 and data[:8] == b"ANGAPLOG", "Wrong raw native producer log header")
    features, = struct.unpack_from("<Q", data, 72)
    tail, = struct.unpack_from("<Q", data, 256)
    options = request["workload"]
    require(features == (17 if "payload_schedule" in options else 1), "Wrong native producer payload capability")
    records = options["messages"] + options["warmup"]
    # Native records have a 128-byte header, one 32-byte destination, and 64-byte alignment.
    expected = records // len(lengths) * sum(publishing.aligned_size(160 + width) for width in lengths)
    require(tail == 4096 + expected, "Quiescent native log tail differs from exact scheduled records")
    return tail - 4096


def verify_trial(root, manifest, request):
    options = manifest["options"]
    directory, binary = attempt_path(root, request), binary_for(manifest, request)
    recorded = load_json((directory / "request.json").read_text())
    require(recorded["request"] == request, f"{directory}: requested case changed")
    version = manifest["builds"][request["revision"]]["version"]
    if request["family"] == "publishing":
        mode = request["mode"]
        command = recorded["command"]
        if options["cpu_pair"]:
            require(command[:3] == ["taskset", "-c", str(options["cpu_pair"][0])], "Wrong Publishing CPU")
            command = command[3:]
        require(len(command) == 7 and command[:5] == [str(binary), mode, request["acknowledgment"],
                str(request["payload_bytes"]), str(options["samples"])] and
                Path(command[5]).name == "session" and Path(command[6]).name == "samples.csv",
                "Wrong original Publishing command")
        return publishing.verify_attempt(directory, request, options["samples"], version, mode,
                                         LENGTHS if mode.startswith("bounded-") else None)
    require(load_json((directory / "result.json").read_text()) == dict(return_code=0), "Direct trial failed")
    require(load_json((directory / "affinity.json").read_text())["requested"] == options["cpu_pair"],
            "Direct CPU pair differs from the collection manifest")
    workload = request["workload"]
    lengths = LENGTHS if workload.get("payload_schedule") == "mixed" else (workload["payload_bytes"],)
    verified = matched.validate_reliable_attempt(directory, request, workload, version, binary, lengths)
    measured = workload["messages"]
    for populations in verified["per_length"].values():
        require(populations["delivery_latency"]["count"] == measured // len(lengths), "Wrong per-length population")
    delivery = verified["per_input"][0]
    return dict(verified_messages=verified["delivered"], completed_messages_per_second=verified["consumer_completed_per_second"],
                delivered_application_bytes=measured // len(lengths) * sum(lengths),
                native_committed_bytes_including_warmup=log_bytes(directory, request, lengths),
                delivery_latency=delivery["delivery_latency"], completion_latency=delivery["completion_latency"],
                per_length=verified["per_length"], actor_start_skew_ns=verified["actor_start_skew_ns"])


def median_tree(values):
    sample = values[0]
    if sample is None:
        require(all(value is None for value in values), "Mixed absent and present measurements")
        return None
    if isinstance(sample, dict):
        return {key: median_tree([value[key] for value in values]) for key in sample}
    return statistics.median(values)


def paired_changes(left, right, metrics):
    result = {}
    for name in metrics:
        key, _, quantile = name.partition(".")
        old = [trial[key][quantile] if quantile else trial[key] for trial in left]
        new = [trial[key][quantile] if quantile else trial[key] for trial in right]
        if all(value > 0 for value in old):
            deltas = [100 * (value / base - 1) for base, value in zip(old, new)]
            result[name] = dict(median=statistics.median(deltas), minimum=min(deltas), maximum=max(deltas))
    return result


def summarize(scenarios, reports):
    result = {}
    for case, scenario in scenarios.items():
        lanes = {lane: [report["metrics"] for report in reports
                         if report["request"]["case"] == case and report["request"]["lane"] == lane]
                 for lane in scenario["lanes"]}
        control, *others = lanes
        metrics = ("completed_messages_per_second", "delivery_latency.p99_ns") if scenario["family"] == "direct" else (
            "completed_cycles_per_second", "initial_publish_ns.p99_ns", "completion_call_ns.p99_ns",
            "verified_completion_ns.p99_ns")
        result[case] = dict(lanes={name: median_tree(values) for name, values in lanes.items()},
                            paired_change_percent={f"{name}_vs_{control}": paired_changes(lanes[control], lanes[name], metrics)
                                                   for name in others})
    return dict(format=FORMAT, attempts=len(reports), cases=result)


def reconstruct(root, write=False):
    manifest = load_json((root / "manifest.json").read_text())
    require(manifest["format"] == FORMAT, "Not a bounded-byte study")
    verify_options(manifest["options"])
    required_files = set(CASE_INPUTS)
    observed_files = {path.name for path in (root / "runner-source").iterdir() if path.is_file()}
    require(observed_files == set(manifest["runner_sha256"]) == required_files, "Incomplete runner source evidence")
    for name, digest in manifest["runner_sha256"].items():
        require(sha256(root / "runner-source" / name) == digest, f"Runner source digest changed: {name}")
    scenarios, attempts = plan(manifest["options"])
    actual = {child.name for child in root.iterdir() if child.is_dir() and child.name.isdecimal()}
    require(actual == {attempt_path(root, request).name for request in attempts} and
            len(attempts) == manifest["attempts"], "Raw attempts do not match the declared plan")
    require(load_json((root / "failures.json").read_text()) == [], "Original run retained failed attempts")
    reports = []
    for request in attempts:
        reports.append(dict(request=request, metrics=verify_trial(root, manifest, request)))
    summary = summarize(scenarios, reports)
    if write:
        write_json(root / "reports.json", reports)
        write_json(root / "summary.json", summary)
    else:
        require(reports == load_json((root / "reports.json").read_text()) and
                summary == load_json((root / "summary.json").read_text()), "Stored results differ from raw reconstruction")
    print(f"Verified {len(attempts)} raw direct and Publishing attempts under {root}", flush=True)


def collect(options):
    selection = {name: getattr(options, name) for name in ("rounds", "messages", "warmup", "samples",
                                                         "lead_ms", "timeout", "cpu_pair")}
    verify_options(selection)
    if selection["cpu_pair"]:
        require(hasattr(os, "sched_getaffinity") and set(selection["cpu_pair"]) <= os.sched_getaffinity(0),
                "Requested CPU pair is unavailable")
    _, attempts = plan(selection)
    builds = {revision: build_identity(options, revision) for revision in REVISIONS}
    require(builds["baseline"]["commit"] != builds["candidate"]["commit"], "Baseline and candidate source must differ")
    output = options.output.resolve()
    output.mkdir(parents=True)
    (output / "runner-source").mkdir()
    for name in CASE_INPUTS:
        (output / "runner-source" / name).write_bytes(Path(__file__).with_name(name).read_bytes())
    manifest = dict(format=FORMAT, host_label=options.host_label, uname=platform.uname()._asdict(),
                    start_utc=datetime.now(timezone.utc).isoformat(), builds=builds, options=selection,
                    nanomsg=dict(version="1.3.0", commit="73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a"),
                    attempts=len(attempts), runner_sha256={name: sha256(output / "runner-source" / name)
                                                           for name in CASE_INPUTS})
    write_json(output / "manifest.json", manifest)
    failures = []
    for request in attempts:
        result = execute(output, manifest, request)
        if result["return_code"] != 0:
            failures.append(dict(request=request, result=result))
        print(request["attempt"], request["case"], request["lane"], result["return_code"], flush=True)
    write_json(output / "failures.json", failures)
    require(not failures, f"{len(failures)} attempts failed; original evidence remains at {output}")
    reconstruct(output, write=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    collection = commands.add_parser("collect")
    for revision in REVISIONS:
        collection.add_argument("--" + revision, required=True, type=Path)
        collection.add_argument("--" + revision + "-source", required=True, type=Path)
        collection.add_argument("--" + revision + "-commit", required=True)
    collection.add_argument("--output", required=True, type=Path)
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--cpu-pair", nargs=2, type=int)
    collection.add_argument("--rounds", type=int, default=6)
    collection.add_argument("--messages", type=int, default=65536)
    collection.add_argument("--warmup", type=int, default=8192)
    collection.add_argument("--samples", type=int, default=4096)
    collection.add_argument("--lead-ms", type=int, default=20)
    collection.add_argument("--timeout", type=int, default=60)
    commands.add_parser("verify").add_argument("output", type=Path)
    options = parser.parse_args()
    if options.command == "collect":
        collect(options)
    else:
        reconstruct(options.output)


if __name__ == "__main__":
    main()
