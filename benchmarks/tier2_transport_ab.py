#!/usr/bin/env python3
"""Collect and replay independent Tier 2 transport experiments on a hosted runner."""
import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
from statistics import median
import tempfile
import traceback

import publishing_study as publishing
import recorded_connection_study as provenance
import run_ipc_comparison as ipc
import source_selection_study as source

require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256
STUDIES = ("fanout-validation", "ephemeral-queue-full", "producer-credit")
ORDERS = (
    ("baseline", "candidate", "control"),
    ("control", "candidate", "baseline"),
    ("baseline", "control", "candidate"),
    ("candidate", "control", "baseline"),
)
FORMAT = "angaria-tier2-transport-v1"


def plan(study):
    if study == "fanout-validation":
        cases, _ = publishing.plan(payloads=(64,), history=2048, warmup=2048, messages=16384, pressure=False)
        cells = [(name, profile, case) for name, case in cases.items()
                 for profile in ("native-none", "native-required")]
    else:
        profiles = ("ephemeral-none",) if study == "ephemeral-queue-full" else ("strict-none", "strict-required")
        cells = []
        for profile in profiles:
            for name, depth, rate in (("depth1", 1, 0), ("depth64", 64, 0), ("paced100k", 64, 100_000)):
                case = dict(inputs=1, layout="distinct", payload_bytes=64, messages=16384, warmup=2048,
                            budget_ms=30000, ring_slots=depth)
                if rate:
                    case["offer_rate"] = rate
                cells.append((name, profile, case))
    attempts = []
    for index, order in enumerate(ORDERS):
        for name, profile, case in (cells if index % 2 == 0 else reversed(cells)):
            for revision in order:
                attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, case=name,
                                     profile=profile, revision=revision, dimensions=case))
    return attempts


def affinity(study):
    if study == "fanout-validation" or not hasattr(os, "sched_getaffinity"):
        return None
    cpus = sorted(os.sched_getaffinity(0))
    require(len(cpus) >= 2, "Point-to-point Linux timing needs two permitted CPUs")
    return {"producer-0": cpus[0], "consumer": cpus[-1]}


def lane(request):
    return "baseline" if request["revision"] == "control" else request["revision"]


def observations(directory, manifest, request):
    binary = manifest["builds"][lane(request)]["executable"]
    case = request["dimensions"]
    version = manifest["version"]
    if manifest["study"] == "fanout-validation":
        command = load_json((directory / "setup.command.json").read_text())
        require(command[0] == binary, "Publishing binary differs from the frozen build")
        report = publishing.validate_attempt(directory, request, case, version, None)
        return dict(verified=report["verified_logical"], deliveries=report["verified_deliveries"],
                    verified_per_second=report["verified_logical_per_second"],
                    delivery_p99_ns=report["delivery_to_last"]["p99_ns"],
                    producer_send_p50_ns=report["producer_successful_api"]["p50_ns"],
                    producer_send_p99_ns=report["producer_successful_api"]["p99_ns"],
                    producer_cpu_ns_per_publication=sum(report["participant_resources"]["producer"][key]
                                                             for key in ("user_ns", "system_ns")) / report["verified_logical"],
                    queue_full_retries=report["producer_retries"])
    report = source.validate_attempt(directory, request, case, version, manifest["dependency"],
                                     manifest["cpus"], binary)
    warmup = case["warmup"]
    producer = source.read_samples(directory / "producer-0.samples.bin")[warmup:]
    retries = sum(row[8] for row in producer)
    if case["ring_slots"] == 1:
        require(retries > 0, "The one-credit workload never exercised QueueFull")
    resources = report["local_window_resources"]["producer-0"]
    result = dict(verified=report["delivered"], deliveries=report["delivered"],
                  verified_per_second=report["completed_per_second"],
                  delivery_p99_ns=report["per_input"][0]["delivery"]["p99_ns"],
                  producer_send_p50_ns=source.quantiles([row[4] - row[3] for row in producer])["p50_ns"],
                  producer_send_p99_ns=source.quantiles([row[4] - row[3] for row in producer])["p99_ns"],
                  producer_cpu_ns_per_publication=sum(resources[key] for key in ("user_ns", "system_ns")) / report["delivered"],
                  queue_full_retries=retries)
    if rate := case.get("offer_rate"):
        actors = load_json((directory / "actors.json").read_text())
        receive = source.read_samples(directory / "consumer.samples.bin")[warmup:]
        due = [actors["t0_ns"] + (row[1] - warmup) * 1_000_000_000 // rate for row in receive]
        require(all(time <= row[2] for time, row in zip(due, receive)), "Publication preceded its schedule")
        result["scheduled_delivery_p99_ns"] = source.quantiles([row[3] - time for time, row in zip(due, receive)])["p99_ns"]
    return result


def summarize(rows):
    cohorts = {}
    for row in rows:
        request, metrics = row["request"], row["metrics"]
        cell = (request["case"], request["profile"])
        cohorts.setdefault(cell, {}).setdefault(request["round"], {})[request["revision"]] = metrics
    summaries = []
    for (case, profile), rounds in cohorts.items():
        metrics = {}
        for name in rounds[1]["baseline"]:
            base = [round_["baseline"][name] for round_ in rounds.values()]
            candidate = [round_["candidate"][name] for round_ in rounds.values()]
            control = [round_["control"][name] for round_ in rounds.values()]
            entry = dict(baseline=median(base), candidate=median(candidate), control=median(control))
            if min(base) > 0:
                changes = [100 * (b / a - 1) for a, b in zip(base, candidate)]
                noise = [100 * abs(b / a - 1) for a, b in zip(base, control)]
                entry.update(paired_change_pct=median(changes), pair_changes_pct=changes,
                             control_abs_change_pct=median(noise), control_abs_changes_pct=noise)
            metrics[name] = entry
        summaries.append(dict(case=case, profile=profile, rounds=len(rounds), metrics=metrics))
    return summaries


def collect(options):
    output = options.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    attempts = plan(options.study)
    root = Path(__file__).resolve().parents[1]
    binaries = dict(baseline=options.base_binary.resolve(strict=True), candidate=options.head_binary.resolve(strict=True))
    commits = dict(baseline=options.stock, candidate=options.head)
    manifest = dict(format=FORMAT, study=options.study, host=options.host, cpus=affinity(options.study),
                    dependency=ipc.pinned_dependency(), version=(root / "VERSION").read_text().strip(),
                    commits=commits, attempts=attempts, raw_sha256={}, failures=[], builds={},
                    started_utc=datetime.now(timezone.utc).isoformat())
    for revision, binary in binaries.items():
        destination = output / revision
        destination.mkdir()
        _, build = provenance.build_snapshot(binary, destination)
        for name in ("flags.make", "link.txt"):
            path = binary.parent / "CMakeFiles" / (binary.name + ".dir") / name
            retained = destination / "provenance" / (binary.name + "-" + name)
            retained.write_bytes(path.read_bytes())
            build["sha256"][retained.name] = sha256(retained)
        manifest["builds"][revision] = dict(build, executable=str(binary))
    write_json(output / "manifest.json", manifest)
    for request in attempts:
        case = request["dimensions"]
        binary = binaries[lane(request)]
        with tempfile.TemporaryDirectory(prefix="tier2-") as temporary:
            directory = Path(temporary)
            write_json(directory / "request.json", request)
            try:
                if options.study == "fanout-validation":
                    publishing.execute(binary, request, case, directory, 40, 120, None)
                else:
                    source.execute(binary, request, case, directory, 40, 120, manifest["cpus"])
                metrics = observations(directory, manifest, request)
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(dict(request=request, metrics=metrics), sort_keys=True) + "\n")
            except Exception:
                failure = traceback.format_exc()
                (directory / "failure.txt").write_text(failure)
                manifest["failures"].append(dict(attempt=request["attempt"], traceback=failure))
                print(failure, flush=True)
            finally:
                name, checksum = source.archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][name] = checksum
                write_json(output / "manifest.json", manifest)
        print(f"Retained {request['attempt']}/{len(attempts)} {request['case']} {request['profile']} {request['revision']}",
              flush=True)
        require(not manifest["failures"], "Attempt failed; retained original evidence")
    for revision, binary in binaries.items():
        require(sha256(binary) == manifest["builds"][revision]["sha256"]["executable"],
                "Benchmark executable changed during collection")
    manifest["finished_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    attempts = plan(manifest["study"])
    require(manifest["format"] == FORMAT and manifest["attempts"] == attempts and
            manifest["dependency"] == ipc.pinned_dependency() and not manifest["failures"] and
            "finished_utc" in manifest, "Study incomplete or plan mismatch")
    expected = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in attempts}
    require(expected == set(manifest["raw_sha256"]) ==
            {str(path.relative_to(output)) for path in (output / "raw").iterdir()}, "Raw attempt manifest differs")
    for revision, build in manifest["builds"].items():
        directory = output / revision / "provenance"
        for path in directory.iterdir():
            require(sha256(path) == build["sha256"][path.name], "Build provenance changed")
    reconstructed = []
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(sha256(output / name) == manifest["raw_sha256"][name], "Attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="tier2-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(output / name, directory)
            require(load_json((directory / "request.json").read_text()) == request, "Attempt request differs")
            reconstructed.append(dict(request=request, metrics=observations(directory, manifest, request)))
    require(reconstructed == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "Reconstructed metrics differ")
    if (output / "summary.json").exists():
        require(load_json((output / "summary.json").read_text()) == summarize(reconstructed), "Retained summary differs")
    else:
        write_json(output / "summary.json", summarize(reconstructed))
    print(f"Verified {len(reconstructed)} raw attempts", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("action", choices=("collect", "verify"))
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--study", choices=STUDIES)
    for name in ("host", "stock", "head"):
        parser.add_argument("--" + name)
    for name in ("base-binary", "head-binary"):
        parser.add_argument("--" + name, type=Path)
    options = parser.parse_args()
    if options.action == "collect":
        collect(options)
    else:
        verify(options.output)


if __name__ == "__main__":
    main()
