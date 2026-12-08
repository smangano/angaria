#!/usr/bin/env python3
"""Measure matched IPC transports carrying pre-encoded FIX and JSON messages."""

import argparse
from functools import lru_cache
from itertools import permutations
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import tempfile
from traceback import format_exc

import bounded_byte_study as bounded
import loss_study as loss

ROOT = Path(__file__).resolve().parents[1]
FORMAT = "angaria-fix-json-ipc-v1"
PAYLOADS = ("fix", "json")
SIZES = (72, 256, 512, 1024)
PROFILES = ("nanomsg", "recover-none", "recover-required")
ORDERS = tuple(permutations(PROFILES))
REQUIRE = loss.require


def plan(smoke):
    cases = [(fixture, size) for fixture in PAYLOADS for size in SIZES]
    attempts = []
    for round_index, profiles in enumerate(ORDERS[:1] if smoke else ORDERS):
        offset = (3 * round_index) % len(cases)
        ordered = cases[offset:] + cases[:offset]
        if round_index % 2:
            ordered.reverse()
        for fixture, size in ordered:
            for position, profile in enumerate(profiles, 1):
                workload = dict(inputs=1, messages=1024 if smoke else 8192, warmup=64 if smoke else 512,
                                payload_bytes=size, payload_schedule="constant", payload_fixture=fixture,
                                ring_slots=64, consumer_delay_ms=0, budget_ms=30000)
                if fixture == "fix" and profile != "nanomsg":
                    workload["bounded_format"] = "fix_tag_value"
                attempts.append(dict(attempt=len(attempts) + 1, round=round_index + 1, position=position,
                                     format=fixture, payload_bytes=size, profile=profile, workload=workload))
    return attempts


@lru_cache(maxsize=len(SIZES) * len(PAYLOADS) * 8704)
def fixture_hash(fixture, size, sequence):
    # Reconstruct complete application bytes independently of the C++ worker.
    if fixture == "fix":
        body = (f"35=0\x0149=SEND\x0156=T\x0134={sequence:07d}\x01"
                "52=20261206-22:00:00\x01").encode("ascii")
        if size > 72:
            width = {256: 178, 512: 434, 1024: 945}[size]
            body += b"112=" + b"X" * width + b"\x01"
        packet = f"8=FIX.4.4\x019={len(body)}\x01".encode("ascii") + body
        packet += f"10={sum(packet) % 256:03d}\x01".encode("ascii")
    else:
        prefix = f'{{"seq":{sequence},"event":"heartbeat","text":"'.encode("ascii")
        packet = prefix + b"X" * (size - len(prefix) - 2) + b'"}'
    REQUIRE(len(packet) == size, "Fixture construction differs from the requested byte count")
    result = 14695981039346656037
    for byte in packet:
        result = ((result ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return result


def payload_hash(case, input_id, sequence, _start):
    REQUIRE(input_id == 0, "Text fixtures use one FIFO input")
    return fixture_hash(case["payload_fixture"], case["payload_bytes"], sequence)


def host_identity():
    model, vendor, placement = platform.processor(), "", []
    if platform.system() == "Linux":
        info = subprocess.check_output(["lscpu"], env={**os.environ, "LC_ALL": "C"}, text=True)
        values = dict(tuple(part.strip() for part in line.split(":", 1)) for line in info.splitlines() if ":" in line)
        model, vendor = values.get("Model name", model), values.get("Vendor ID", vendor)
        available = sorted(os.sched_getaffinity(0), reverse=True)
        REQUIRE(len(available) >= 2, "Two logical CPUs are required")
        siblings = Path(f"/sys/devices/system/cpu/cpu{available[0]}/topology/thread_siblings_list")
        same_core = siblings.read_text().strip() if siblings.is_file() else ""
        placement = available[:2]
        for cpu in available[1:]:
            other = Path(f"/sys/devices/system/cpu/cpu{cpu}/topology/thread_siblings_list")
            if same_core and other.is_file() and other.read_text().strip() != same_core:
                placement = [cpu, available[0]]
                break
    return dict(arch=platform.machine(), cpu_model=model, vendor=vendor,
                platform=platform.platform(), role_cpus=placement,
                actions_run_id=os.environ.get("GITHUB_RUN_ID"),
                actions_run_attempt=os.environ.get("GITHUB_RUN_ATTEMPT"),
                actions_job=os.environ.get("GITHUB_JOB"), runner_image=os.environ.get("ImageVersion"))


def pinned_source(commit):
    snapshot = loss.frozen_source(commit)
    for file in ("benchmarks/fix_json_ipc.py", "benchmarks/bounded_byte_study.py",
                 "benchmarks/publishing_retry_study.py", "benchmarks/matched_input_study.py"):
        pinned = subprocess.check_output(["git", "show", f"{commit}:{file}"], cwd=ROOT)
        REQUIRE((ROOT / file).read_bytes() == pinned, f"Measurement helper differs from frozen source: {file}")
        snapshot["sha256"][file] = loss.sha256(ROOT / file)
    return snapshot


def verify_attempt(directory, request, manifest):
    case = request["workload"]
    REQUIRE(loss.load_json((directory / "request.json").read_text()) == request, "Recorded request differs")
    affinity = loss.load_json((directory / "affinity.json").read_text())
    REQUIRE(affinity["requested"] == (manifest["host"]["role_cpus"] or None), "CPU placement differs")
    for role in ("consumer", "producer"):
        events = (directory / f"{role}.stdout.txt").read_text().splitlines()
        ready = loss.load_json(events[0])
        REQUIRE(ready.get("payload_fixture") == request["format"] and
                ready.get("payload_bytes") == request["payload_bytes"], "Worker fixture differs")
    result = loss.validate_attempt(directory, request, case, manifest["source"]["version"],
                                   payload_hash_for=payload_hash, embedded_timestamp=False)
    REQUIRE(result["delivered"] == case["messages"] and result["lost"] == 0, "Incomplete verified delivery")
    result["native_committed_bytes_including_warmup"] = bounded.log_bytes(directory, request, (case["payload_bytes"],))
    return result


def collect(options):
    output = options.output.resolve()
    binary = (options.build / "angaria_loss_comparison").resolve(strict=True)
    snapshot = pinned_source(options.commit)
    host = host_identity()
    REQUIRE(options.smoke or (platform.system() == "Linux" and host["arch"] == "x86_64"),
            "Qualification uses Linux x86-64; use --smoke on other hosts")
    cache = binary.parent / "CMakeCache.txt"
    REQUIRE(Path(loss.provenance.cache_values(cache)["CMAKE_HOME_DIRECTORY"]).resolve() == ROOT,
            "The executable must be built from this frozen checkout")
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    files, build = loss.provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        original = binary.parent / "CMakeFiles" / "angaria_loss_comparison.dir" / name
        retained = output / "provenance" / ("angaria_loss_comparison-" + name)
        shutil.copyfile(original, retained)
        build["sha256"][retained.name] = loss.sha256(retained)

    attempts = plan(options.smoke)
    manifest = dict(format=FORMAT, complete=False, smoke=options.smoke, source=snapshot, host=host,
                    runner=options.runner, dependency=loss.ipc.pinned_dependency(), build=build,
                    attempts=attempts, raw_sha256={}, failures=[])
    manifest_path = output / "manifest.json"
    loss.write_json(manifest_path, manifest)
    for request in attempts:
        index = request["attempt"]
        print(f"{index}/{len(attempts)} {request['format']} {request['payload_bytes']} B {request['profile']}", flush=True)
        with tempfile.TemporaryDirectory(prefix="fix-json-attempt-") as temporary:
            directory = Path(temporary)
            loss.write_json(directory / "request.json", request)
            try:
                loss.execute(binary, request, request["workload"], directory, 45, 100,
                             host["role_cpus"] or None, retain_log_header=True)
                loss.write_json(directory / "report.json", verify_attempt(directory, request, manifest))
            except BaseException:
                details = format_exc()
                (directory / "traceback.txt").write_text(details)
                manifest["failures"].append(index)
                print(details, flush=True)
            finally:
                path, digest = loss.source.archive_attempt(directory, output, index)
                manifest["raw_sha256"][path] = digest
                loss.write_json(manifest_path, manifest)
            if manifest["failures"]:
                break

    manifest["source_after"] = pinned_source(options.commit)
    REQUIRE(manifest["source_after"] == snapshot, "Build source changed during the collection")
    for name, path in files.items():
        REQUIRE(loss.sha256(path) == build["sha256"][name], f"Build artifact changed: {name}")
    manifest["executable_sha256_after"] = loss.sha256(binary)
    manifest["complete"] = not manifest["failures"] and len(manifest["raw_sha256"]) == len(attempts)
    loss.write_json(manifest_path, manifest)
    REQUIRE(manifest["complete"], "Collection failed; the original failed attempt is retained")


def verify(options):
    evidence = options.evidence.resolve(strict=True)
    manifest = loss.load_json((evidence / "manifest.json").read_text())
    REQUIRE(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"],
            "Incomplete or failed collection")
    REQUIRE(manifest["source"] == manifest["source_after"] and
            manifest["executable_sha256_after"] == manifest["build"]["sha256"]["executable"],
            "Retained source or executable provenance changed")
    REQUIRE(manifest["dependency"] == loss.ipc.pinned_dependency(), "Nanomsg build pin differs")
    attempts = plan(manifest["smoke"])
    REQUIRE(manifest["attempts"] == attempts, "Retained schedule differs from the benchmark plan")
    for name, digest in manifest["build"]["sha256"].items():
        if name not in ("angaria.a", "nanomsg.a", "executable"):
            REQUIRE(Path(name).name == name and loss.sha256(evidence / "provenance" / name) == digest,
                    f"Build provenance differs: {name}")

    names = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in attempts}
    REQUIRE(names == set(manifest["raw_sha256"]) and
            names == {f"raw/{file.name}" for file in (evidence / "raw").iterdir()}, "Raw attempt inventory differs")
    cells = {(fixture, size, profile): [] for fixture in PAYLOADS for size in SIZES for profile in PROFILES}
    for request in attempts:
        path = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        REQUIRE(loss.sha256(evidence / path) == manifest["raw_sha256"][path], f"Attempt SHA-256 differs: {path}")
        with tempfile.TemporaryDirectory(prefix="fix-json-verify-") as temporary:
            directory = Path(temporary)
            loss.source.extract_attempt(evidence / path, directory)
            result = verify_attempt(directory, request, manifest)
            REQUIRE(result == loss.load_json((directory / "report.json").read_text()), "Derived attempt differs")
        item, = result["per_input"]
        acknowledgment = item["completion_latency"]
        key = (request["format"], request["payload_bytes"], request["profile"])
        cells[key].append(dict(round=request["round"], completed_messages_per_second=result["delivered_per_second"],
                               delivery_p99_ns=item["delivery_latency"]["p99_ns"],
                               delivery_p50_ns=item["delivery_latency"]["p50_ns"],
                               completion_p99_ns=acknowledgment["p99_ns"] if acknowledgment else None))

    result = dict(runner=manifest["runner"], host=manifest["host"], commit=manifest["source"]["commit"],
                  version=manifest["source"]["version"], attempts=len(attempts), rounds=1 if manifest["smoke"] else 6,
                  sizes=list(SIZES), cells=[dict(format=fixture, payload_bytes=size, profile=profile, run_metrics=rows)
                                           for (fixture, size, profile), rows in cells.items()])
    loss.write_json(options.output, result)
    print(f"Verified {len(attempts)} attempts from raw worker samples and fixture hashes")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    subcommands = parser.add_subparsers(dest="operation", required=True)
    collecting = subcommands.add_parser("collect")
    collecting.add_argument("--build", type=Path, required=True)
    collecting.add_argument("--commit", required=True)
    collecting.add_argument("--runner", required=True)
    collecting.add_argument("--output", type=Path, required=True)
    collecting.add_argument("--smoke", action="store_true")
    checking = subcommands.add_parser("verify")
    checking.add_argument("evidence", type=Path)
    checking.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    if options.operation == "collect":
        REQUIRE(re.fullmatch(r"[0-9a-f]{40}", options.commit) is not None, "Use the full runtime commit")
        collect(options)
    else:
        verify(options)


if __name__ == "__main__":
    main()
