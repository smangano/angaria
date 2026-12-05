#!/usr/bin/env python3
"""Measure recorded Queue depth and delivery latency at matched offered rates."""

import argparse
from bisect import bisect_right
import json
from pathlib import Path
import platform
import re
import sys
import tempfile

sys.dont_write_bytecode = True
import run_ipc_comparison as ipc
import source_selection_study as source

FORMAT = "angaria-backlog-sweep-v1"
BINARY = "angaria_source_selection_comparison"
REVISIONS = ("baseline", "candidate")
RATES = (200_000, 400_000, 550_000, 625_000, 675_000, 725_000, 800_000, 0)
CREDITS = (8, 16, 32, 64, 128, 256)
require, load_json, sha256, write_json = source.require, source.load_json, source.sha256, source.write_json


def plan(options):
    pilot = options["pilot"]
    fixed = options["fixed_rate"]
    require(fixed in RATES and fixed > 0, "Fixed-rate credit sweep must use a scheduled rate")
    require(options["rounds"] == (1 if pilot else 4), "The pilot takes one round and qualification takes four")
    require(len(options["cpus"]) == 2 and len(set(options["cpus"])) == 2 and min(options["cpus"]) >= 0,
            "Supply distinct producer and receiver CPUs")
    cells = {(rate, 64): ["rate"] for rate in RATES}
    for credits in ((16, 32, 64) if pilot else CREDITS):
        for rate in (fixed, 0):
            cells.setdefault((rate, credits), []).append("credit")
    choices = list(cells)
    requests = []
    for index in range(options["rounds"]):
        offset = index * 5 % len(choices)
        order = choices[offset:] + choices[:offset]
        if index % 2:
            order.reverse()
        for position, (rate, credits) in enumerate(order):
            revisions = REVISIONS if (position + index) % 2 == 0 else REVISIONS[::-1]
            for revision in revisions:
                requests.append(dict(attempt=len(requests) + 1, round=index + 1, offer_rate=rate,
                                     credits=credits, revision=revision, profile="rr-none",
                                     sweeps=cells[(rate, credits)]))
    return requests


def workload(options, request):
    pilot = options["pilot"]
    # Both revisions exercise the same owning finite send and receive calls.
    values = dict(inputs=1, layout="distinct", payload_bytes=64, messages=4096 if pilot else 32768,
                  warmup=1024 if pilot else 4096, budget_ms=30000, ring_slots=request["credits"],
                  receive_wait="spin", receive_slice_us=10000, burst_gap_us=0, burst_messages=8,
                  send_wait="native", receive_stall_us=0)
    if request["offer_rate"]:
        values["offer_rate"] = request["offer_rate"]
    return values


def tool_hashes():
    directory = Path(__file__).resolve().parent
    names = {Path(__file__).name, *(Path(name).name for name in source.SCRIPT_INPUTS)}
    return {name: sha256(directory / name) for name in sorted(names)}


def build_snapshot(directory, pin):
    require(re.fullmatch(r"[0-9a-f]{40}", pin), "Use full baseline and candidate revisions")
    cache = directory / "CMakeCache.txt"
    settings = source.provenance.cache_values(cache)
    require(settings.get("CMAKE_BUILD_TYPE") == "Release" and settings.get("ANGARIA_ENABLE_DIAGNOSTICS") == "OFF" and
            settings.get("ANGARIA_ENABLE_CACHEGRIND") == "OFF", "Use uninstrumented Release builds")
    root = Path(settings["CMAKE_HOME_DIRECTORY"])
    adapter = ("source_selection_comparison.cpp", "ipc_comparison_support.h")
    files = [*root.glob("src/*"), *root.glob("include/angaria/**/*"), root / "VERSION", root / "CMakeLists.txt",
             *(root / "benchmarks" / name for name in adapter)]
    executable = directory / BINARY
    target = directory / "CMakeFiles" / (BINARY + ".dir")
    return dict(commit=pin, version=(root / "VERSION").read_text().strip(), executable=str(executable),
                executable_sha256=sha256(executable), cache_sha256=sha256(cache),
                compile_flags_sha256=sha256(target / "flags.make"), link_command_sha256=sha256(target / "link.txt"),
                source_sha256={str(file.relative_to(root)): sha256(file) for file in sorted(files) if file.is_file()})


def actor_cpus(options):
    return dict(zip(("producer-0", "consumer"), options["cpus"]))


def inspect_attempt(directory, manifest, request):
    case = workload(manifest["options"], request)
    build = manifest["builds"][request["revision"]]
    validated = source.validate_attempt(directory, request, case, build["version"], manifest["dependency"],
                                        actor_cpus(manifest["options"]), build["executable"])
    producer = source.read_samples(directory / "producer-0.samples.bin")
    receiver = source.read_samples(directory / "consumer.samples.bin")
    accepted = [row[4] for row in producer]
    entered = [row[11] for row in producer]
    require(accepted == sorted(accepted) and entered == sorted(entered), "Producer times must advance across serial calls")
    actors = load_json((directory / "actors.json").read_text())
    rate = request["offer_rate"]
    values = dict(offer_lag=[], scheduled_delivery=[], before_receive=[], in_receive=[],
                  accepted_backlog_lower=[], accepted_backlog_upper=[])
    for row in receiver[case["warmup"]:]:
        seq, logical, delivered, receive_start = row[1], row[2], row[3], row[11]
        if rate:
            due = actors["t0_ns"] + (seq - case["warmup"]) * 1_000_000_000 // rate
            require(due <= logical, "A producer started before the scheduled offer")
            values["offer_lag"].append(logical - due)
            values["scheduled_delivery"].append(delivered - due)
        values["before_receive"].append(max(0, receive_start - logical))
        values["in_receive"].append(delivered - max(receive_start, logical))
        values["accepted_backlog_lower"].append(max(0, bisect_right(accepted, receive_start) - seq))
        values["accepted_backlog_upper"].append(max(0, bisect_right(entered, receive_start) - seq))
    metrics = dict(verified_messages=validated["delivered"],
                   completed_messages_per_second=validated["completed_per_second"],
                   delivery_p99_ns=validated["per_input"][0]["delivery"]["p99_ns"],
                   proven_credit_waits=validated["credit_wait"]["proven_credit_waits"])
    for key, samples in values.items():
        suffix = "_p99" if key.startswith("accepted_backlog") else "_p99_ns"
        metrics[key + suffix] = source.quantiles(samples)["p99_ns"] if samples else None
    for role, suffix in (("producer-0", "producer"), ("consumer", "consumer")):
        done = actors["done"][role]
        metrics[suffix + "_cpu_pct"] = (100 * (done["user_ns"] + done["system_ns"]) /
                                      (done["phase_end_ns"] - done["phase_start_ns"]))
    return dict(request=request, metrics=metrics)


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    requests = plan(manifest["options"])
    require(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"] and
            manifest["attempts"] == requests and manifest["tool_sha256"] == tool_hashes(),
            "Incomplete or changed backlog sweep")
    expected = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in requests}
    require(expected == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Raw attempt set differs from the frozen plan")
    rows = []
    for request in requests:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = output / name
        require(sha256(path) == manifest["raw_sha256"][name], "Raw attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-backlog-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(path, directory)
            require(load_json((directory / "request.json").read_text()) == request, "Raw attempt request differs")
            rows.append(inspect_attempt(directory, manifest, request))
    require(rows == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "Reconstructed observations differ from the original reports")
    print(f"Verified {len(rows)} original backlog sweep attempts", flush=True)
    return manifest, rows


def collect(args):
    options = dict(pilot=args.pilot, rounds=1 if args.pilot else 4, fixed_rate=args.fixed_rate, cpus=args.cpus)
    requests = plan(options)
    output = args.output.resolve()

    def snapshots():
        return {revision: build_snapshot(getattr(args, revision).resolve(), getattr(args, revision + "_commit"))
                for revision in REVISIONS}

    builds = snapshots()
    for name in ("benchmarks/source_selection_comparison.cpp", "benchmarks/ipc_comparison_support.h"):
        require(builds["baseline"]["source_sha256"][name] == builds["candidate"]["source_sha256"][name],
                "Compared runtimes have different adapters")
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    manifest = dict(format=FORMAT, complete=False, options=options, builds=builds, dependency=ipc.pinned_dependency(),
                    host=dict(label=args.host, platform=platform.platform()), tool_sha256=tool_hashes(),
                    raw_sha256={}, attempts=requests, failures=[], command=sys.argv)
    write_json(output / "manifest.json", manifest)
    for request in requests:
        with tempfile.TemporaryDirectory(prefix="angaria-backlog-") as temporary:
            directory = Path(temporary)
            write_json(directory / "request.json", request)
            try:
                build = builds[request["revision"]]
                source.execute(build["executable"], request, workload(options, request), directory, 45, 25,
                               actor_cpus(options))
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(inspect_attempt(directory, manifest, request), sort_keys=True) + "\n")
            except BaseException as failure:
                manifest["failures"].append(dict(request=request, error=repr(failure)))
                (directory / "failure.txt").write_text(repr(failure) + "\n")
                raise
            finally:
                name, digest = source.archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][name] = digest
                write_json(output / "manifest.json", manifest)
        print(f"Retained {request['attempt']}/{len(requests)} {request['revision']} "
              f"{request['offer_rate'] or 'unpaced'} at {request['credits']} credits", flush=True)
    require(builds == snapshots() and manifest["tool_sha256"] == tool_hashes(), "Build or verifier changed during collection")
    manifest["complete"] = True
    write_json(output / "manifest.json", manifest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    for revision in REVISIONS:
        collection.add_argument("--" + revision, type=Path, required=True)
        collection.add_argument("--" + revision + "-commit", required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus", nargs=2, type=int, required=True, metavar=("PRODUCER", "CONSUMER"))
    collection.add_argument("--fixed-rate", type=int, default=625_000)
    collection.add_argument("--pilot", action="store_true")
    collection.add_argument("--output", type=Path, required=True)
    commands.add_parser("verify").add_argument("output", type=Path)
    args = parser.parse_args()
    if args.action == "collect":
        collect(args)
    else:
        verify(args.output)


if __name__ == "__main__":
    main()
