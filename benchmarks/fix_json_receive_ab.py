#!/usr/bin/env python3
"""Collect and reconstruct paired FIX/JSON IPC runs for a receive-path change."""

import argparse
from bisect import bisect_left
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from traceback import format_exc

import fix_json_ipc as fix
import loss_study as loss


FORMAT = "angaria-fix-json-receive-ab-v1"
SIDES = ("base", "head")
HELPERS = (*loss.SCRIPT_INPUTS, "benchmarks/fix_json_ipc.py", "benchmarks/bounded_byte_study.py",
           "benchmarks/publishing_retry_study.py", "benchmarks/matched_input_study.py")
BUILD_SETTINGS = (
    "CMAKE_BUILD_TYPE", "CMAKE_GENERATOR", "CMAKE_C_COMPILER", "CMAKE_CXX_COMPILER",
    "CMAKE_C_FLAGS", "CMAKE_C_FLAGS_RELEASE", "CMAKE_CXX_FLAGS", "CMAKE_CXX_FLAGS_RELEASE",
    "CMAKE_EXE_LINKER_FLAGS", "CMAKE_EXE_LINKER_FLAGS_RELEASE", "CMAKE_OSX_ARCHITECTURES",
    "CMAKE_OSX_DEPLOYMENT_TARGET", "ANGARIA_BUILD_IPC_COMPARISON", "ANGARIA_ENABLE_DIAGNOSTICS",
    "ANGARIA_ENABLE_CACHEGRIND",
)
BUILD_BINARIES = ("angaria.a", "nanomsg.a", "executable")
DRIVER = Path(__file__).resolve()


def plan(smoke):
    # Reuse the exact payload fixtures, counts and pair-group rotation of the
    # original benchmark. Keep each revision pair adjacent in the schedule.
    attempts = []
    for attempt in fix.plan(smoke):
        revisions = ("base",) if attempt["profile"] == "nanomsg" else (
            SIDES if attempt["round"] % 2 else tuple(reversed(SIDES)))
        for revision in revisions:
            attempts.append(dict(attempt, attempt=len(attempts) + 1, revision=revision))
    return attempts


def source_inputs(root, commit):
    snapshot = loss.provenance.source_snapshot(commit, root=root)
    snapshot["version"] = (root / "VERSION").read_text().strip()
    for name in HELPERS:
        frozen = subprocess.check_output(["git", "show", f"{commit}:{name}"], cwd=root)
        data = (root / name).read_bytes()
        loss.require(data == frozen, f"Unfrozen benchmark helper: {root / name}")
        snapshot["sha256"][name] = loss.sha256(root / name)
    return snapshot


def validate_sources(sources):
    base, head = (sources[side] for side in SIDES)
    loss.require(base["commit"] != head["commit"], "Compare distinct revisions")
    benchmark_inputs = {
        name for snapshot in (base, head) for name in snapshot["sha256"]
        if name.startswith("benchmarks/") or name == "CMakeLists.txt"
    }
    for name in sorted(benchmark_inputs):
        loss.require(base["sha256"].get(name) == head["sha256"].get(name), f"Benchmark inputs changed: {name}")
    for name in HELPERS:
        loss.require(loss.sha256(DRIVER.parents[1] / name) == base["sha256"].get(name),
                     f"Loaded helper differs from the recorded inputs: {name}")


def retain_build(root, binary, output):
    settings = loss.provenance.cache_values(binary.parent / "CMakeCache.txt")
    loss.require(Path(settings["CMAKE_HOME_DIRECTORY"]).resolve() == root,
                 f"Executable is not configured from the requested source tree: {binary}")
    output.mkdir()
    files, build = loss.provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        original = binary.parent / "CMakeFiles" / "angaria_loss_comparison.dir" / name
        retained = output / "provenance" / ("angaria_loss_comparison-" + name)
        shutil.copyfile(original, retained)
        files[retained.name] = original
        build["sha256"][retained.name] = loss.sha256(retained)
    build["settings"] = {name: settings.get(name, "") for name in BUILD_SETTINGS}
    build["binary"] = str(binary)
    return files, build


def verify_attempt(directory, request, manifest):
    side = request["revision"]
    binary = manifest["builds"][side]["binary"]
    events = [loss.load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    starts = [event for event in events if event["kind"] == "start"]
    loss.require(sorted(event["worker"] for event in starts) == ["consumer", "producer", "setup"],
                 "Missing or duplicate worker launches")
    setup = next(event["argv"] for event in starts if event["worker"] == "setup")
    session = Path(setup[6])
    loss.require(session.is_absolute(), "Worker setup lacks its absolute Session path")
    for event in starts:
        role = event["worker"]
        argv = loss.load_json((directory / (role + ".command.json")).read_text())
        offset = 3 if role != "setup" and manifest["host"]["role_cpus"] else 0
        sample = None if role == "setup" else Path(argv[-1])
        loss.require(sample is None or (sample.is_absolute() and sample.name == role + ".bin"),
                     f"Incorrect worker sidecar path: {role}")
        expected = loss.command(binary, role, request["profile"], request["workload"], session, sample)
        loss.require(argv == event["argv"] and argv[offset:] == expected,
                     f"Executed command differs from the recorded {side} workload: {role}")
    return fix.verify_attempt(directory, request, dict(host=manifest["host"], source=manifest["sources"][side]))


def collect_attempt(binary, request, output, manifest):
    index = request["attempt"]
    print(f"{index}/{len(manifest['attempts'])} {request['format']} {request['payload_bytes']} B "
          f"{request['profile']} {request['revision']}", flush=True)
    with tempfile.TemporaryDirectory(prefix="fix-receive-ab-") as temporary:
        directory = Path(temporary)
        loss.write_json(directory / "request.json", request)
        try:
            loss.execute(binary, request, request["workload"], directory, 45, 100,
                         manifest["host"]["role_cpus"] or None, retain_log_header=True)
            loss.write_json(directory / "report.json", verify_attempt(directory, request, manifest))
        except BaseException:
            details = format_exc()
            (directory / "traceback.txt").write_text(details)
            manifest["failures"].append(index)
            print(details, flush=True)
            raise
        finally:
            name, digest = loss.source.archive_attempt(directory, output, index)
            manifest["raw_sha256"][name] = digest
            loss.write_json(output / "manifest.json", manifest)


def collect(options):
    output = options.output.resolve()
    roots, commits, binaries = {}, {}, {}
    for side in SIDES:
        roots[side] = getattr(options, f"{side}_root").resolve(strict=True)
        commits[side] = getattr(options, f"{side}_commit")
        loss.require(re.fullmatch(r"[0-9a-f]{40}", commits[side]), "Use full source commit IDs")
        binaries[side] = (getattr(options, f"{side}_build") / "angaria_loss_comparison").resolve(strict=True)
    loss.require(binaries["base"] != binaries["head"], "Use an independently built executable for each revision")
    host = fix.host_identity()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    shutil.copyfile(DRIVER, output / DRIVER.name)
    sources = {side: source_inputs(roots[side], commits[side]) for side in SIDES}
    validate_sources(sources)
    files, builds = {}, {}
    for side in SIDES:
        files[side], builds[side] = retain_build(roots[side], binaries[side], output / side)
    loss.require(builds["base"]["settings"] == builds["head"]["settings"], "Build settings differ")
    attempts = plan(options.smoke)
    manifest = dict(format=FORMAT, complete=False, smoke=options.smoke, sources=sources, builds=builds, host=host,
                    runner=options.runner, dependency=loss.ipc.pinned_dependency(), driver_sha256=loss.sha256(DRIVER),
                    attempts=attempts, raw_sha256={}, failures=[])
    manifest_path = output / "manifest.json"
    loss.write_json(manifest_path, manifest)
    for request in attempts:
        collect_attempt(binaries[request["revision"]], request, output, manifest)
    manifest["sources_after"] = {side: source_inputs(roots[side], commits[side]) for side in SIDES}
    manifest["build_sha256_after"] = {
        side: {name: loss.sha256(path) for name, path in files[side].items()} for side in SIDES
    }
    loss.require(manifest["sources_after"] == sources and all(
        manifest["build_sha256_after"][side] == builds[side]["sha256"] for side in SIDES),
        "Source or build artifact changed during collection")
    manifest["complete"] = True
    loss.write_json(manifest_path, manifest)


def run_metrics(directory, request, result):
    item, = result["per_input"]
    acknowledgment = item["completion_latency"]
    first = request["workload"]["warmup"]
    produced = loss.raw_rows(directory / "producer.bin")[first:]
    received = loss.raw_rows(directory / "consumer.bin")[first:]
    sends = [row[5] for row in produced]
    post_return = [max(0, r[5] - p[5]) for p, r in zip(produced, received)]
    outstanding = [max(0, bisect_left(sends, row[5]) - index - 1) for index, row in enumerate(received)]
    return dict(round=request["round"], attempt=request["attempt"],
                completed_messages_per_second=result["delivered_per_second"],
                delivery_p50_ns=item["delivery_latency"]["p50_ns"], delivery_p99_ns=item["delivery_latency"]["p99_ns"],
                completion_p99_ns=acknowledgment["p99_ns"] if acknowledgment else None,
                producer_send_p99_ns=loss.loss_quantiles([row[5] - row[4] for row in produced])["p99_ns"],
                delivery_from_send_return_p99_ns=loss.loss_quantiles(post_return)["p99_ns"],
                later_send_returns_p99=loss.loss_quantiles(outstanding)["p99_ns"],
                queue_full_retries_per_message=sum(row[10] for row in produced) / len(produced),
                producer_cpu_ns=result["producer_cpu_ns"], consumer_cpu_ns=result["consumer_cpu_ns"])


def verify(options):
    evidence = options.evidence.resolve(strict=True)
    manifest = loss.load_json((evidence / "manifest.json").read_text())
    loss.require(manifest["format"] == FORMAT and manifest["complete"] is True and not manifest["failures"],
                 "Incomplete or failed A/B collection")
    loss.require(manifest["driver_sha256"] == loss.sha256(DRIVER) == loss.sha256(evidence / DRIVER.name),
                 "Use the original pinned A/B driver for reconstruction")
    loss.require(manifest["sources"] == manifest["sources_after"], "Source provenance changed")
    validate_sources(manifest["sources"])
    loss.require(manifest["dependency"] == loss.ipc.pinned_dependency(), "Nanomsg dependency differs")
    loss.require(manifest["builds"]["base"]["settings"] == manifest["builds"]["head"]["settings"],
                 "Build settings differ")
    for side in SIDES:
        build = manifest["builds"][side]
        hashes = build["sha256"]
        loss.require(hashes == manifest["build_sha256_after"][side], f"{side} build provenance changed")
        for name, digest in hashes.items():
            if name not in BUILD_BINARIES:
                path = evidence / side / "provenance" / name
                loss.require(Path(name).name == name and not path.is_symlink() and loss.sha256(path) == digest,
                             f"{side} build provenance differs: {name}")
        settings = loss.provenance.cache_values(evidence / side / "provenance" / "CMakeCache.txt")
        loss.require(build["settings"] == {name: settings.get(name, "") for name in BUILD_SETTINGS},
                     f"{side} settings do not match the retained build cache")

    attempts = plan(manifest["smoke"])
    loss.require(manifest["attempts"] == attempts, "Retained schedule differs from the benchmark plan")
    names = {f"raw/attempt-{attempt['attempt']:04d}.tar.gz" for attempt in attempts}
    loss.require(names == set(manifest["raw_sha256"]) == {
        f"raw/{file.name}" for file in (evidence / "raw").iterdir()}, "Raw attempt inventory differs")
    cells = {}
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = evidence / name
        loss.require(path.is_file() and not path.is_symlink() and loss.sha256(path) == manifest["raw_sha256"][name],
                     f"Attempt SHA-256 differs: {name}")
        with tempfile.TemporaryDirectory(prefix="fix-receive-verify-") as temporary:
            directory = Path(temporary)
            loss.source.extract_attempt(path, directory)
            result = verify_attempt(directory, request, manifest)
            loss.require(result == loss.load_json((directory / "report.json").read_text()), "Derived attempt differs")
            key = (request["format"], request["payload_bytes"], request["profile"], request["revision"])
            cells.setdefault(key, []).append(run_metrics(directory, request, result))

    summary = dict(format=FORMAT, runner=manifest["runner"], host=manifest["host"], attempts=len(attempts),
                   rounds=1 if manifest["smoke"] else len(fix.ORDERS), sizes=list(fix.SIZES), smoke=manifest["smoke"],
                   sources={side: {field: manifest["sources"][side][field] for field in ("commit", "version")}
                            for side in SIDES},
                   cells=[dict(format=fixture, payload_bytes=size, profile=profile, revision=side, run_metrics=runs)
                          for (fixture, size, profile, side), runs in sorted(cells.items())])
    loss.write_json(options.summary, summary)
    print(f"Verified {len(attempts)} A/B attempts from original worker samples and fixture hashes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    operations = parser.add_subparsers(dest="operation", required=True)
    gathering = operations.add_parser("collect")
    for side in SIDES:
        gathering.add_argument(f"--{side}-root", type=Path, required=True)
        gathering.add_argument(f"--{side}-build", type=Path, required=True)
        gathering.add_argument(f"--{side}-commit", required=True)
    gathering.add_argument("--runner", required=True)
    gathering.add_argument("--output", type=Path, required=True)
    gathering.add_argument("--smoke", action="store_true")
    checking = operations.add_parser("verify")
    checking.add_argument("--evidence", type=Path, required=True)
    checking.add_argument("--summary", type=Path, required=True)
    args = parser.parse_args()
    if args.operation == "collect":
        collect(args)
    else:
        verify(args)


if __name__ == "__main__":
    main()
