#!/usr/bin/env python3
"""Collect and reconstruct verified fixed and mixed-length IPC cohorts."""

import argparse
from contextlib import redirect_stderr, redirect_stdout
import os
from pathlib import Path
import re
import shutil
from statistics import median
import sys
import tempfile
import traceback

sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import bounded_byte_study as bounded
import loss_study as loss
import run_ipc_comparison as ipc
import matched_input_study as matched

FORMAT = "angaria-release-qualification-transport-v1"
REVISIONS = ("baseline", "candidate")
PROFILES = ("recover-none", "recover-required", "nanomsg")
BUILD_ID_KEYS = ("CMAKE_CXX_COMPILER", "CMAKE_CXX_FLAGS", "CMAKE_CXX_FLAGS_RELEASE",
                 "CMAKE_OSX_DEPLOYMENT_TARGET", "CMAKE_OSX_ARCHITECTURES", "CMAKE_OSX_SYSROOT")
RUNNER_FILES = {
    name: Path(bounded.__file__).with_name(name) for name in bounded.CASE_INPUTS
}
RUNNER_FILES["transport.py"] = Path(__file__).resolve()
require, load_json, write_json, sha256 = loss.require, loss.load_json, loss.write_json, loss.sha256


def plan(baseline, smoke):
    fixed = dict(inputs=1, ring_slots=64, consumer_delay_ms=0, budget_ms=60000,
                 nanomsg_topology="separate", messages=4096 if smoke else 16384,
                 warmup=512 if smoke else 4096, payload_bytes=64)
    mixed = dict(fixed, messages=4096 if smoke else 8192, warmup=512,
                 payload_bytes=bounded.LENGTHS[-1], payload_schedule="mixed")
    cases = {"fixed-64": fixed, "mixed-64-to-1024": mixed}
    lanes = [(revision, profile) for revision in REVISIONS if baseline or revision == "candidate"
             for profile in PROFILES[:2]]
    lanes.append(("candidate", "nanomsg"))
    rounds = 1 if smoke else (5 if baseline else 6)
    attempts = []
    for index in range(rounds):
        names = list(cases)
        if index % 2:
            names.reverse()
        for case in names:
            offset = (index + list(cases).index(case)) % len(lanes)
            for revision, profile in lanes[offset:] + lanes[:offset]:
                attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, case=case,
                                     revision=revision, profile=profile))
    return cases, attempts


def snapshot_build(options, revision, output):
    binary = getattr(options, revision).resolve(strict=True)
    source = getattr(options, revision + "_source").resolve(strict=True)
    commit = getattr(options, revision + "_commit")
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Specify a full source commit")
    require(binary.name == "angaria_loss_comparison", "Expected the loss comparison target")
    cache = loss.provenance.cache_values(binary.parent / "CMakeCache.txt")
    require(Path(cache["CMAKE_HOME_DIRECTORY"]).resolve() == source, "CMake home differs from the measured source")
    lane = output / revision
    lane.mkdir()
    paths, build = loss.provenance.build_snapshot(binary, lane)
    for name in ("flags.make", "link.txt"):
        original = binary.parent / "CMakeFiles/angaria_loss_comparison.dir" / name
        label = "angaria_loss_comparison-" + name
        shutil.copyfile(original, lane / "provenance" / label)
        paths[label] = original
        build["sha256"][label] = sha256(original)
    for name in ("VERSION", "CMakeLists.txt", "benchmarks/loss_comparison.cpp",
                 "benchmarks/bounded_payload_schedule.h", "benchmarks/ipc_comparison_support.h"):
        original = source / name
        label = "source-" + original.name
        shutil.copyfile(original, lane / "provenance" / label)
        paths[label] = original
        build["sha256"][label] = sha256(original)
    timed_flags = next(line for line in paths["angaria_loss_comparison-flags.make"].read_text().splitlines()
                       if line.startswith("CXX_FLAGS ="))
    toolchain = {key: cache.get(key) for key in BUILD_ID_KEYS}
    toolchain["timed_target_flags"] = timed_flags
    build.update(binary=str(binary), source=str(source), version=(source / "VERSION").read_text().strip(),
                 commit=commit, toolchain=toolchain)
    return paths, build


def validate_trial(directory, manifest, request, case):
    build = manifest["builds"][request["revision"]]
    lengths = bounded.LENGTHS if case.get("payload_schedule") == "mixed" else (case["payload_bytes"],)
    rate = matched.validate_reliable_attempt(directory, request, case, build["version"], build["binary"], lengths)
    require(load_json((directory / "affinity.json").read_text())["requested"] == manifest["cpu_pair"],
            "Actor placement differs from the run manifest")
    for role in ("setup", "producer", "consumer"):
        require(not (directory / (role + ".stderr.txt")).read_bytes(), f"{role} emitted stderr")
    message_count = case["messages"]
    require(rate["delivered"] == message_count and rate["accepted"] == message_count and rate["lost"] == 0,
            "The verified reliable population changed")
    per_length = {}
    for length, latency in rate["per_length"].items():
        require(latency["delivery_latency"]["count"] == message_count // len(lengths),
                "The verified population per payload length changed")
        per_length[length] = latency["delivery_latency"]["p99_ns"]
    latency = rate["per_input"][0]
    completion = latency["completion_latency"]
    return dict(
        verified_messages=message_count,
        completed_messages_per_second=rate["consumer_completed_per_second"],
        delivery_p99_ns=latency["delivery_latency"]["p99_ns"],
        required_completion_p99_ns=completion["p99_ns"] if completion else None,
        producer_cpu_ns_per_message=rate["producer_cpu_ns"] / message_count,
        consumer_cpu_ns_per_message=rate["consumer_cpu_ns"] / message_count,
        total_cpu_ns_per_message=(rate["producer_cpu_ns"] + rate["consumer_cpu_ns"]) / message_count,
        native_committed_bytes_including_warmup=bounded.log_bytes(directory, dict(request, workload=case), lengths),
        delivery_p99_ns_by_payload_bytes=per_length,
    )


def summarize(manifest, cases, reports):
    result = {}
    for case, workload in cases.items():
        lanes = {}
        for request, metrics in reports:
            if request["case"] == case:
                name = request["revision"] + "/" + request["profile"]
                lanes.setdefault(name, []).append(metrics)
        metrics = ("completed_messages_per_second", "delivery_p99_ns", "total_cpu_ns_per_message")
        matched_changes = {key.removeprefix("candidate/") + "_vs_nanomsg":
                           bounded.paired_changes(lanes["candidate/nanomsg"], trials, metrics)
                           for key, trials in lanes.items() if key in ("candidate/recover-none", "candidate/recover-required")}
        revision_changes = {profile: bounded.paired_changes(lanes["baseline/" + profile],
                                                           lanes["candidate/" + profile], metrics)
                            for profile in PROFILES[:2] if "baseline/" + profile in lanes}
        result[case] = dict(workload=workload, medians={key: bounded.median_tree(trials) for key, trials in lanes.items()},
                            sample_counts={key: len(trials) for key, trials in lanes.items()},
                            matched_change_pct=matched_changes, revision_change_pct=revision_changes)
    return dict(format=FORMAT, host=manifest["host"], cpu_pair=manifest["cpu_pair"], nanomsg=manifest["nanomsg"],
                sources={key: {name: build[name] for name in ("commit", "version")}
                         for key, build in manifest["builds"].items()},
                verified_attempts=len(reports), cases=result)


def collect(options, output, manifest):
    has_baseline = options.baseline is not None
    revisions = REVISIONS if has_baseline else ("candidate",)
    cases, requests = plan(has_baseline, options.smoke)
    inputs = {name: snapshot_build(options, name, output) for name in revisions}
    builds = {name: item[1] for name, item in inputs.items()}
    if has_baseline:
        base, head = (builds[name] for name in REVISIONS)
        require(base["commit"] != head["commit"], "Baseline and candidate must identify different revisions")
        require(base["toolchain"] == head["toolchain"], "Use matched toolchains and Release flags")
    runner = output / "runner-source"
    runner.mkdir()
    for name, origin in RUNNER_FILES.items():
        shutil.copyfile(origin, runner / name)
    manifest.update(format=FORMAT, host=options.host_label, cpu_pair=options.cpu_pair, smoke=options.smoke,
                    builds=builds, nanomsg=loss.ipc.pinned_dependency(), cases=cases, requests=requests,
                    raw_sha256={}, runner_sha256={name: sha256(runner / name) for name in RUNNER_FILES})
    write_json(output / "manifest.json", manifest)
    (output / "raw").mkdir()
    reports = []
    for request in requests:
        number = request["attempt"]
        directory = output / f"attempt-{number:04d}"
        directory.mkdir()
        print(f"{number}/{len(requests)} {request['case']} {request['revision']}/{request['profile']}", flush=True)
        try:
            case = cases[request["case"]]
            binary = Path(builds[request["revision"]]["binary"])
            loss.execute(binary, request, case, directory, 90, 100, options.cpu_pair, retain_log_header=True)
            result = validate_trial(directory, manifest, request, case)
            write_json(directory / "result.json", result)
            reports.append((request, result))
        except BaseException:
            (directory / "failure.txt").write_text(traceback.format_exc())
            raise
        finally:
            path, digest = matched.archive_verified_attempt(directory, output, number)
            manifest["raw_sha256"][path] = digest
            write_json(output / "manifest.json", manifest)
    for paths, build in inputs.values():
        require(all(sha256(path) == build["sha256"][name] for name, path in paths.items()),
                "Build inputs changed during the cohort")
    manifest["complete"] = True
    write_json(output / "manifest.json", manifest)
    write_json(output / "summary.json", summarize(manifest, cases, reports))


def reconstruct(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["format"] == FORMAT and manifest.get("complete") is True, "Incomplete transport collection")
    require(set(manifest["builds"]) in ({"candidate"}, set(REVISIONS)), "Invalid measured revision set")
    cases, requests = plan("baseline" in manifest["builds"], manifest["smoke"])
    require((cases, requests) == (manifest["cases"], manifest["requests"]), "Qualification plan changed")
    require(manifest["nanomsg"] == loss.ipc.pinned_dependency(), "Recorded nanomsg dependency changed")
    require(set(manifest["runner_sha256"]) == set(RUNNER_FILES), "Missing or extra runner provenance")
    for name, digest in manifest["runner_sha256"].items():
        require(sha256(output / "runner-source" / name) == digest, "Runner input checksum changed")
    for revision, build in manifest["builds"].items():
        for name, digest in build["sha256"].items():
            if name not in ipc.BINARY_BUILD_INPUTS:
                require(name == Path(name).name and sha256(output / revision / "provenance" / name) == digest,
                        "Build provenance checksum changed")
    expected = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in requests}
    require(set(manifest["raw_sha256"]) == expected and
            {str(path.relative_to(output)) for path in (output / "raw").iterdir()} == expected,
            "Missing or extra raw attempts")
    reports = []
    for request in requests:
        path = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(sha256(output / path) == manifest["raw_sha256"][path], "Original attempt checksum changed")
        with tempfile.TemporaryDirectory(prefix="angaria-release-transport-") as temporary:
            directory = Path(temporary)
            loss.source.extract_attempt(output / path, directory)
            result = validate_trial(directory, manifest, request, cases[request["case"]])
            require(result == load_json((directory / "result.json").read_text()), "Original report differs")
            reports.append((request, result))
    summary = summarize(manifest, cases, reports)
    require(summary == load_json((output / "summary.json").read_text()), "Original transport summary differs")
    return summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    collection = commands.add_parser("collect")
    for revision in REVISIONS:
        collection.add_argument("--" + revision, type=Path, required=revision == "candidate")
        collection.add_argument("--" + revision + "-source", type=Path, required=revision == "candidate")
        collection.add_argument("--" + revision + "-commit", required=revision == "candidate")
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--cpu-pair", nargs=2, type=int)
    collection.add_argument("--smoke", action="store_true")
    collection.add_argument("--output", type=Path, required=True)
    verify = commands.add_parser("verify")
    verify.add_argument("evidence", type=Path)
    verify.add_argument("summary", type=Path)
    options = parser.parse_args()
    if options.command == "verify":
        require(not options.summary.exists(), "Choose a new path for the reconstructed summary")
        summary = reconstruct(options.evidence.resolve(strict=True))
        write_json(options.summary, summary)
        print(f"Verified {summary['verified_attempts']} fixed and mixed transport attempts")
        return
    require(all(item is None for item in (options.baseline, options.baseline_source, options.baseline_commit)) or
            all(item is not None for item in (options.baseline, options.baseline_source, options.baseline_commit)),
            "Supply all three baseline options together")
    if options.cpu_pair:
        require(hasattr(os, "sched_getaffinity") and len(set(options.cpu_pair)) == 2 and
                set(options.cpu_pair) <= os.sched_getaffinity(0), "Choose two distinct available Linux CPUs")
    output = options.output.resolve()
    output.mkdir(parents=True)
    with (output / "collector.stdout.log").open("w") as stdout, (output / "collector.stderr.log").open("w") as stderr:
        with redirect_stdout(stdout), redirect_stderr(stderr):
            try:
                collect(options, output, dict(complete=False))
            except BaseException:
                traceback.print_exc()
                raise
    print(f"Verified transport collection retained at {output}")


if __name__ == "__main__":
    main()
