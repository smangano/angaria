#!/usr/bin/env python3
"""Collect and replay the bounded ephemeral Queue comparison."""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import platform
import statistics
import sys
import tempfile

sys.dont_write_bytecode = True
import backlog_sweep as build
import run_ipc_comparison as ipc
import source_selection_study as source

FORMAT = "angaria-ephemeral-queue-v1"
FIRST_COLLECTOR_SHA256 = "dabbc351490ccab27cb21d365e3a0b02f970d31c31d18caee742af473c29e7e9"
PRIMARY_REPLAY_SHA256 = "9f7e02cc68d987d35936bc32c35db6099d24dcc8df779532d0ce6da79606d828"
PROFILES = ("ephemeral-none", "strict-none", "nanomsg")
CELLS = ((64, 0), (1024, 0), (64, 100_000))
WIDE_PACED = (1024, 100_000)
require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256


def plan(smoke, wide_paced=False):
    require(type(smoke) is bool, "Invalid smoke flag")
    require(type(wide_paced) is bool and not (wide_paced and smoke), "Invalid wide paced cohort")
    requests = []
    workloads = (WIDE_PACED,) if wide_paced else CELLS
    for round_index in range(1 if smoke else 4):
        # Reverse the block order on alternate rounds and rotate within each
        # block so a profile does not always run in the same position.
        cells = workloads if round_index % 2 == 0 else workloads[::-1]
        for payload, offer_rate in cells:
            offset = (workloads.index((payload, offer_rate)) + round_index) % len(PROFILES)
            profiles = PROFILES[offset:] + PROFILES[:offset]
            for position, profile in enumerate(profiles, 1):
                requests.append(dict(attempt=len(requests) + 1, round=round_index + 1, position=position,
                                     profile=profile, payload=payload, offer_rate=offer_rate))
    return requests


def workload(options, request):
    values = dict(inputs=1, layout="distinct", payload_bytes=request["payload"],
                  messages=128 if options["smoke"] else 16384, warmup=32 if options["smoke"] else 2048,
                  budget_ms=30000, ring_slots=64)
    if request["offer_rate"]:
        values["offer_rate"] = request["offer_rate"]
    return values


def actor_cpus(options):
    cpus = options["cpus"]
    require(cpus is None or (len(cpus) == 2 and len(set(cpus)) == 2 and
                             all(type(cpu) is int and cpu >= 0 for cpu in cpus)), "Invalid actor CPU affinity")
    return None if cpus is None else dict(zip(("producer-0", "consumer"), cpus))


def tool_hashes():
    directory = Path(__file__).resolve().parent
    names = {Path(__file__).name, Path(build.__file__).name, *(Path(name).name for name in source.SCRIPT_INPUTS)}
    return {name: sha256(directory / name) for name in sorted(names)}


def inspect_attempt(directory, manifest, request):
    options = manifest["options"]
    case = workload(options, request)
    snapshot = manifest["build"]
    result = source.validate_attempt(directory, request, case, snapshot["version"], manifest["dependency"],
                                     actor_cpus(options), snapshot["executable"])
    actors = load_json((directory / "actors.json").read_text())
    verified = dict(verified_messages=result["delivered"], completed_messages_per_second=result["completed_per_second"],
                    delivery_p50_ns=result["per_input"][0]["delivery"]["p50_ns"],
                    delivery_p99_ns=result["per_input"][0]["delivery"]["p99_ns"])
    if request["offer_rate"]:
        scheduled = []
        t0 = actors["t0_ns"]
        for row in source.read_samples(directory / "consumer.samples.bin")[case["warmup"]:]:
            due = t0 + (row[1] - case["warmup"]) * 1_000_000_000 // request["offer_rate"]
            require(due <= row[2], "Producer offered a frame before its scheduled time")
            scheduled.append(row[3] - due)
        verified["scheduled_delivery_p99_ns"] = source.quantiles(scheduled)["p99_ns"]
    for role in ("producer-0", "consumer"):
        done = actors["done"][role]
        verified[role + "_cpu_pct"] = (100 * (done["user_ns"] + done["system_ns"]) /
                                     (done["phase_end_ns"] - done["phase_start_ns"]))
    return dict(request=request, metrics=verified)


def spread(values):
    return dict(median=statistics.median(values), minimum=min(values), maximum=max(values))


def summarize(rows):
    cohorts = {}
    for row in rows:
        request = row["request"]
        cell = f'{request["payload"]}B-{request["offer_rate"] or "unpaced"}'
        cohorts.setdefault(cell, {}).setdefault(request["profile"], {})[request["round"]] = row["metrics"]
    result = {}
    for cell, profiles in cohorts.items():
        result[cell] = {}
        control = profiles["strict-none"]
        for profile, rounds in profiles.items():
            metrics = next(iter(rounds.values())).keys()
            entry = {metric: spread([round_[metric] for round_ in rounds.values()]) for metric in metrics}
            if profile == "ephemeral-none":
                entry["paired_change_vs_recorded_percent"] = {
                    metric: spread([100 * (round_[metric] / control[index][metric] - 1)
                                    for index, round_ in rounds.items()])
                    for metric in metrics if metric.endswith(("_ns", "_per_second"))
                    and all(baseline[metric] > 0 for baseline in control.values())
                }
            result[cell][profile] = entry
    return result


def prior_tool_hashes(collector=FIRST_COLLECTOR_SHA256):
    return {**tool_hashes(), Path(__file__).name: collector}


def replay(output, manifest):
    attempts = plan(manifest["options"]["smoke"], manifest["options"].get("wide_paced", False))
    allowed = (tool_hashes(), prior_tool_hashes(), prior_tool_hashes(PRIMARY_REPLAY_SHA256))
    require(manifest["format"] == FORMAT and not manifest["failures"] and
            manifest["attempts"] == attempts and manifest["tool_sha256"] in allowed,
            "Incomplete study or modified replay helpers")
    raw = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in attempts}
    require(raw == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Raw attempt set differs from the frozen plan")
    rows = []
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = output / name
        require(sha256(path) == manifest["raw_sha256"][name], "Raw attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-ephemeral-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(path, directory)
            require(load_json((directory / "request.json").read_text()) == request, "Raw attempt request differs")
            rows.append(inspect_attempt(directory, manifest, request))
    require(rows == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "Reconstructed observations differ")
    return rows


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["complete"], "Collection must finish or be closed by a full raw replay")
    if "collection_manifest_sha256" in manifest:
        require(sha256(output / "manifest.collection.json") == manifest["collection_manifest_sha256"],
                "Original collection manifest changed")
    rows = replay(output, manifest)
    summary = summarize(rows)
    require(summary == load_json((output / "summary.json").read_text()), "Reconstructed summary differs")
    print(f"Verified {len(rows)} original ephemeral Queue attempts", flush=True)
    return manifest, summary


def close_collection(output):
    """Finish the original collector's summary when clock quantization produced a zero baseline."""
    path = output / "manifest.json"
    original = output / "manifest.collection.json"
    manifest = load_json(path.read_text())
    require(not manifest["complete"] and manifest["tool_sha256"] == prior_tool_hashes(),
            "Recovery applies only to an incomplete original collector manifest")
    rows = replay(output, manifest)
    # The original attempt hashes and metrics remain identical. Keep the exact
    # incomplete manifest in the archive alongside the reconstructed summary.
    with original.open("xb") as stream:
        stream.write(path.read_bytes())
    write_json(output / "summary.json", summarize(rows))
    manifest.update(complete=True, completed_utc=datetime.now(timezone.utc).isoformat(),
                    collection_manifest_sha256=sha256(original))
    write_json(path, manifest)
    verify(output)


def collect(args):
    options = dict(smoke=args.smoke, cpus=args.cpus, wide_paced=args.wide_paced)
    cpus = actor_cpus(options)
    require(cpus is None or sys.platform.startswith("linux"), "Independent CPU affinity requires Linux")
    attempts = plan(args.smoke, args.wide_paced)
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    directory = args.build.resolve()
    snapshot = build.build_snapshot(directory, args.commit)
    manifest = dict(format=FORMAT, complete=False, options=options, build=snapshot, dependency=ipc.pinned_dependency(),
                    host=dict(label=args.host, platform=platform.platform()), tool_sha256=tool_hashes(),
                    raw_sha256={}, attempts=attempts, failures=[], command=sys.argv,
                    started_utc=datetime.now(timezone.utc).isoformat())
    write_json(output / "manifest.json", manifest)
    rows = []
    for request in attempts:
        with tempfile.TemporaryDirectory(prefix="angaria-ephemeral-") as temporary:
            original = Path(temporary)
            write_json(original / "request.json", request)
            try:
                source.execute(snapshot["executable"], request, workload(options, request), original, 45, 25, cpus)
                row = inspect_attempt(original, manifest, request)
                rows.append(row)
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(row, sort_keys=True, allow_nan=False) + "\n")
            except BaseException as failure:
                manifest["failures"].append(dict(request=request, error=repr(failure)))
                (original / "failure.txt").write_text(repr(failure) + "\n")
                raise
            finally:
                name, digest = source.archive_attempt(original, output, request["attempt"])
                manifest["raw_sha256"][name] = digest
                write_json(output / "manifest.json", manifest)
        print(f"Retained {request['attempt']}/{len(attempts)} {request['payload']} B "
              f"{request['offer_rate'] or 'unpaced'} {request['profile']}", flush=True)
    require(snapshot == build.build_snapshot(directory, args.commit) and manifest["tool_sha256"] == tool_hashes(),
            "Build or verifier changed during collection")
    write_json(output / "summary.json", summarize(rows))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("--build", type=Path, required=True)
    collection.add_argument("--commit", required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus", nargs=2, type=int, metavar=("PRODUCER", "CONSUMER"))
    dimension = collection.add_mutually_exclusive_group()
    dimension.add_argument("--smoke", action="store_true")
    dimension.add_argument("--wide-paced", action="store_true")
    collection.add_argument("--output", type=Path, required=True)
    commands.add_parser("verify").add_argument("output", type=Path)
    commands.add_parser("close-collection").add_argument("output", type=Path)
    args = parser.parse_args()
    if args.action == "collect":
        collect(args)
    elif args.action == "verify":
        verify(args.output)
    else:
        close_collection(args.output)


if __name__ == "__main__":
    main()
