#!/usr/bin/env python3
"""Retain the unchanged runtime's diagnostic cost guards for milestone completion.

These are same-process ID/send/status/receive/optional-ACK cycles, not IPC
latency or transport throughput. Reconstruct every original XML/stdout record;
keep all timing observations without a wall-clock acceptance threshold.
"""
import argparse
from datetime import datetime, timezone
import itertools
import json
import os
from pathlib import Path
import platform
import shutil
import statistics
import subprocess
import sys
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
import producer_log_append_study as common

require, load_json, write_json, sha256 = common.require, common.load_json, common.write_json, common.sha256
POLICIES = ("strict", "round_robin", "fair", "weighted_random")
BASE_TESTS = {"BufferedMessagingKeepsGateFileAndAllocationWorkOutOfBothHotPaths",
              "RepeatedEmptyPublicReceiveDoesNoHeapFileOrAdministrativeWork",
              "MultiInputSelectionKeepsAllocationNativeAndGateWorkOutOfHotPath",
              "ResumedMultiInputMessagingKeepsColdRecoveryWorkOutOfTheHotPath",
              "LossDiscoveryAndAnchorPositioningShareOneBoundedProbeWithoutHotResourceWork"}


def parse_attempt(directory, linux):
    xml = ET.parse(directory / "tests.xml").getroot()
    require(all(int(xml.get(name, -1)) == 0 for name in ("failures", "errors", "disabled")), "Guard XML failed/disabled")
    tests = list(xml.iter("testcase"))
    require(len(tests) == int(xml.get("tests", -1)) and all(
        case.get("status") == "run" and case.get("result") == "completed" and
        case.find("failure") is None and case.find("skipped") is None for case in tests), "Guard XML is incomplete")
    require(all(case.get("classname") == "PublicRuntimePerformance" for case in tests), "Unexpected guard suite")
    required = BASE_TESTS | ({"GetpidInterceptionObservesActualCalls", "LinuxHotMessagingAvoidsGetpidCallsInBothModes"} if linux else set())
    require(len(tests) == len(required) and {case.get("name") for case in tests} == required,
            "Missing/extra deterministic guard tests")
    public, multi = [], []
    for line in (directory / "stdout.txt").read_text().splitlines():
        for prefix, records in (("PUBLIC_RUNTIME_PERFORMANCE ", public), ("MULTI_SOURCE_PERFORMANCE ", multi)):
            if line.startswith(prefix):
                records.append(load_json(line[len(prefix):]))
    public_keys = [(row["mode"], row["prior_history"]) for row in public]
    require(len(public_keys) == 4 and set(public_keys) == set(itertools.product(("none", "required"), (0, 128))), "Missing/duplicate public guard population")
    keys = [(row["policy"], row["acknowledgment"], row["shared_producer"], row["inputs"], row["resumed_after_reopen"]) for row in multi]
    expected = set(itertools.product(POLICIES, ("none", "required"), (False, True), (1, 2, 4, 8), (False, True)))
    require(len(keys) == 128 and set(keys) == expected, "Missing/duplicate multi-input guard population")
    for row in public:
        require(type(row["prior_history"]) is int, "Invalid public history type")
        require("not IPC latency" in row["scope"] and row["cycles_per_run"] == 256 and row["runs"] == 5 and
                row["warmup_cycles"] == row["prior_history"] + 32, "Guard scope/count changed")
        for field in ("median_cycle_ns", "min_cycle_ns", "max_cycle_ns", "completed_cycles_per_second"):
            common.positive(row[field], field)
        require(row["min_cycle_ns"] <= row["median_cycle_ns"] <= row["max_cycle_ns"], "Unordered guard timings")
    for row in multi:
        require(row["scope"] == "same-process guard, not IPC latency; no timing threshold" and
                type(row["shared_producer"]) is bool and type(row["resumed_after_reopen"]) is bool and
                type(row["inputs"]) is int and row["inputs"] in (1, 2, 4, 8) and
                row["completed"] == 32 * row["inputs"], "Multi-input scope/count changed")
        common.positive(row["nanoseconds_per_publication"], "cycle cost")
        require(all(type(row[field]) is int and row[field] >= 0 for field in ("source_reopen_ns", "catch_up_ns")), "Invalid cold timing")
    return dict(public=public, multi=multi)


def build_snapshot(binary, commit, destination):
    values = {name: entry["value"] for name, entry in common.cache_entries(binary.parent / "CMakeCache.txt").items()}
    require(values.get("CMAKE_BUILD_TYPE") == "Release" and values.get("ANGARIA_ENABLE_DIAGNOSTICS") == "ON", "Use diagnostic Release guards")
    require(all(flag in values.get("CMAKE_CXX_FLAGS", "").split() for flag in ("-Wall", "-Wextra", "-Werror")), "Strict compiler flags missing")
    source = Path(values["CMAKE_HOME_DIRECTORY"])
    snapshot = common.source_snapshot(source)
    require(snapshot["commit"] == commit, "Build source differs from requested frozen commit")
    snapshot["runtime_trees"] = {name: common.git(source, "rev-parse", commit + ":" + name).decode().strip() for name in ("src", "include")}
    snapshot["version"] = (source / "VERSION").read_text().strip()
    destination.mkdir()
    library = common.angaria_library(binary.parent)
    files = {"executable": binary, library.name: library, "CMakeCache.txt": binary.parent / "CMakeCache.txt"}
    for name in ("flags.make", "link.txt"):
        files[name] = binary.parent / "CMakeFiles/angaria_public_runtime_performance.dir" / name
    if sys.platform.startswith("linux"):
        require("ANGARIA_TEST_WRAP_GETPID=1" in files["flags.make"].read_text() and "--wrap=getpid" in files["link.txt"].read_text(), "Linux PID interception missing")
    for name, path in files.items():
        shutil.copyfile(path, destination / name)
    return dict(source=snapshot, files={name: sha256(path) for name, path in files.items()},
                compiler=common.describe([values["CMAKE_CXX_COMPILER"], "--version"]), binary=str(binary))


def validate_requests(manifest, output):
    expected = [(1, 1, "baseline"), (2, 1, "candidate"), (3, 2, "candidate"),
                (4, 2, "baseline"), (5, 3, "baseline"), (6, 3, "candidate")]
    identities = [(row["attempt"], row["pair"], row["variant"]) for row in manifest["attempts"]]
    require(identities == expected, "Original counterbalanced guard plan changed")
    require(manifest["before"]["baseline"]["source"]["runtime_trees"] ==
            manifest["before"]["candidate"]["source"]["runtime_trees"], "Runtime sources differ")
    for row in manifest["attempts"]:
        command = load_json((output / f"attempt-{row['attempt']:02d}" / "command.json").read_text())
        require(type(command) is list and len(command) == 2 and
                command[0] == manifest["before"][row["variant"]]["binary"] and
                command[1].startswith("--gtest_output=xml:") and command[1].endswith("/tests.xml"),
                "Original command does not match its measured variant")


def reconstruct(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["complete"] and len(manifest["attempts"]) == 6 and not manifest["failures"], "Incomplete guard collection")
    require(manifest["before"] == manifest["after"], "Source/binary identity changed")
    validate_requests(manifest, output)
    require(sha256(output / "controller.py") == manifest["controller_sha256"] and
            sha256(output / "producer_log_append_study.py") == manifest["support_sha256"], "Controller evidence changed")
    reports = []
    for variant, build in manifest["before"].items():
        for name, digest in build["files"].items():
            require(sha256(output / "provenance" / variant / name) == digest, "Retained build evidence changed")
    for request in manifest["attempts"]:
        directory = output / f"attempt-{request['attempt']:02d}"
        for name, digest in request["sha256"].items():
            require(sha256(directory / name) == digest, "Original guard evidence changed")
        require(load_json((directory / "exit.json").read_text())["returncode"] == 0, "Original guard process failed")
        report = parse_attempt(directory, manifest["linux"])
        require(report == load_json((directory / "report.json").read_text()), "Guard report differs from original XML/stdout")
        reports.append(dict(request=request, report=report))
    return manifest, reports


def summarize(output, manifest, reports):
    result = dict(scope="Diagnostic same-process cycle costs; not IPC latency or throughput; no timing threshold", host=manifest["host"], public=[], multi=[])
    for kind, identity, metric in (("public", ("mode", "prior_history"), "median_cycle_ns"),
                                   ("multi", ("policy", "acknowledgment", "shared_producer", "inputs", "resumed_after_reopen"), "nanoseconds_per_publication")):
        cases = [tuple(row[key] for key in identity) for row in reports[0]["report"][kind]]
        for key in cases:
            item = dict(case=dict(zip(identity, key)))
            for variant in ("baseline", "candidate"):
                values = [row[metric] for attempt in reports if attempt["request"]["variant"] == variant
                          for row in attempt["report"][kind] if tuple(row[field] for field in identity) == key]
                require(len(values) == 3, "Missing guard pair")
                item[variant] = dict(values=values, median=statistics.median(values), minimum=min(values), maximum=max(values))
            item["cycle_cost_change_percent"] = 100 * (item["candidate"]["median"] / item["baseline"]["median"] - 1)
            result[kind].append(item)
    write_json(output / "summary.json", result)


def collect(options):
    output = options.output.resolve()
    require(not output.exists(), "Refusing to overwrite retained guard evidence")
    output.mkdir(); (output / "provenance").mkdir()
    shutil.copyfile(__file__, output / "controller.py")
    shutil.copyfile(common.__file__, output / "producer_log_append_study.py")
    before = {variant: build_snapshot(getattr(options, variant).resolve(), getattr(options, variant + "_commit"), output / "provenance" / variant)
              for variant in ("baseline", "candidate")}
    require(before["baseline"]["source"]["runtime_trees"] == before["candidate"]["source"]["runtime_trees"], "This scoped guard study requires unchanged runtime sources")
    manifest = dict(format="angaria-completion-guards-v1", complete=False, before=before, attempts=[], failures=[],
                    host=options.host_label, linux=sys.platform.startswith("linux"), platform=platform.uname()._asdict(),
                    started_utc=datetime.now(timezone.utc).isoformat(), controller_sha256=sha256(Path(__file__)), support_sha256=sha256(Path(common.__file__)), cpu_list=options.cpu_list)
    if options.cpu_list is not None:
        require(manifest["linux"] and options.cpu_list >= 0, "CPU placement requires Linux")
        os.sched_setaffinity(0, {options.cpu_list})
    manifest["allowed_cpus"] = sorted(os.sched_getaffinity(0)) if manifest["linux"] else None
    write_json(output / "manifest.json", manifest)
    for pair, order in enumerate((("baseline", "candidate"), ("candidate", "baseline"), ("baseline", "candidate")), 1):
        for variant in order:
            request = dict(attempt=len(manifest["attempts"]) + 1, pair=pair, variant=variant)
            directory = output / f"attempt-{request['attempt']:02d}"; directory.mkdir()
            command = [str(getattr(options, variant).resolve()), "--gtest_output=xml:" + str(directory / "tests.xml")]
            write_json(directory / "command.json", command)
            try:
                with (directory / "stdout.txt").open("wb") as stdout, (directory / "stderr.txt").open("wb") as stderr:
                    result = subprocess.run(command, stdout=stdout, stderr=stderr, timeout=30)
                write_json(directory / "exit.json", dict(returncode=result.returncode))
                require(result.returncode == 0, "Performance guard executable failed")
                report = parse_attempt(directory, manifest["linux"])
                write_json(directory / "report.json", report)
            except BaseException as error:
                manifest["failures"].append(dict(request=request.copy(), error=str(error)))
            request["sha256"] = {path.name: sha256(path) for path in sorted(directory.iterdir()) if path.is_file()}
            manifest["attempts"].append(request); write_json(output / "manifest.json", manifest)
            require(not manifest["failures"], "Guard attempt failed; all original evidence retained")
    # Fresh snapshots verify the actual sources/build files, not cached summaries.
    after = {}
    for variant in ("baseline", "candidate"):
        temporary = output / "provenance" / (variant + "-after")
        after[variant] = build_snapshot(getattr(options, variant).resolve(), getattr(options, variant + "_commit"), temporary)
    manifest["after"] = after; manifest["complete"] = before == after
    write_json(output / "manifest.json", manifest)
    checked, reports = reconstruct(output)
    summarize(output, checked, reports)
    print(json.dumps(dict(verified_attempts=len(reports), host=options.host_label)), flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__); commands = parser.add_subparsers(dest="operation", required=True)
    command = commands.add_parser("collect")
    for variant in ("baseline", "candidate"):
        command.add_argument("--" + variant, type=Path, required=True)
        command.add_argument("--" + variant + "-commit", required=True)
    command.add_argument("--output", type=Path, required=True); command.add_argument("--host-label", required=True)
    command.add_argument("--cpu-list", type=int)
    commands.add_parser("verify").add_argument("output", type=Path)
    options = parser.parse_args()
    if options.operation == "collect":
        collect(options)
    else:
        manifest, reports = reconstruct(options.output.resolve())
        print(json.dumps(dict(verified_attempts=len(reports), host=manifest["host"])))


if __name__ == "__main__":
    main()
