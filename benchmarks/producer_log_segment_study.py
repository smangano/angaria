#!/usr/bin/env python3
"""Collect and strictly replay the matched recorded producer segmentation study."""

import argparse
from datetime import datetime, timezone
import json
from pathlib import Path
import platform
import shutil
import statistics
import struct
import sys
import tempfile

sys.dont_write_bytecode = True
import backlog_sweep as build
import run_ipc_comparison as ipc
import source_selection_study as source

FORMAT = "angaria-producer-segmentation-study-v1"
CELLS = ((64, 0), (1024, 0), (1024, 100_000))
MODES = ("fixed", "segmented", "nanomsg")
SEGMENT_BYTES = 256 * 1024
HEADER_BYTES = 4096
PREFIX_BYTES = HEADER_BYTES + 128
require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256


def plan(smoke):
    require(type(smoke) is bool, "Invalid smoke flag")
    requests = []
    for round_index in range(1 if smoke else 4):
        cells = CELLS if round_index % 2 == 0 else CELLS[::-1]
        for payload, offer_rate in cells:
            offset = (CELLS.index((payload, offer_rate)) + round_index) % len(MODES)
            for position, mode in enumerate(MODES[offset:] + MODES[:offset], 1):
                requests.append(dict(attempt=len(requests) + 1, round=round_index + 1, position=position,
                                     mode=mode, profile="nanomsg" if mode == "nanomsg" else "strict-none",
                                     payload=payload, offer_rate=offer_rate))
    return requests


def workload(options, request):
    # Even a smoke run must publish beyond one 256 KiB extent for 64 B frames.
    smoke = options["smoke"]
    values = dict(inputs=1, layout="distinct", payload_bytes=request["payload"], messages=1024 if smoke else 16384,
                  warmup=64 if smoke else 2048, budget_ms=30000, ring_slots=64, storage_snapshot=1)
    if request["offer_rate"]:
        values["offer_rate"] = request["offer_rate"]
    if request["mode"] == "segmented":
        values["segment_bytes"] = SEGMENT_BYTES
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


def u64(data, offset):
    return struct.unpack_from("<Q", data, offset)[0]


def first_record(data, logical_offset, sender, payload_bytes):
    record = data[HEADER_BYTES:]
    require(len(record) == 128 and record[:4] == b"ANPR" and struct.unpack_from("<HH", record, 4) == (1, 1),
            "Missing initial direct-publication header")
    expected_bytes = (160 + payload_bytes + 63) // 64 * 64
    require(u64(record, 8) == expected_bytes and u64(record, 16) == logical_offset and
            u64(record, 24) == sender["incarnation"] and u64(record, 96) == payload_bytes and
            struct.unpack_from("<H", record, 112)[0] == sender["task"],
            "Recorded extent begins with the wrong producer, offset or frame size")
    ordinal = u64(record, 104)
    require(ordinal > 0 and u64(record, 32) == ordinal, "First publication/record identity differs")
    return ordinal, expected_bytes


def inspect_storage(directory, request, case, actors, sent):
    files = load_json((directory / "producer-0.samples.storage.json").read_text())["files"]
    if request["mode"] == "nanomsg":
        require(files == [], "nanomsg unexpectedly has recorded producer files")
        return {}, []
    sender = actors["ready"]["producer-0"]
    control_name = f'producer-{sender["task"]}.messages.ang'
    expected_owner = (sender["session_high"], sender["session_low"], sender["task"])
    indexed = {}
    for entry in files:
        name = entry["name"]
        size = source.integer(entry["file_bytes"], "producer file length", 1)
        source.integer(entry["allocated_bytes"], "allocated producer bytes")
        prefix = bytes.fromhex(entry["prefix_hex"])
        require(name not in indexed and len(prefix) == min(size, PREFIX_BYTES), "Duplicate or truncated storage file evidence")
        indexed[name] = (size, prefix, source.integer(entry["device"], "producer storage device"),
                         source.integer(entry["inode"], "producer storage inode", 1))
    require(control_name in indexed, "Missing producer control file evidence")
    control_size, control, device, inode = indexed.pop(control_name)
    require(control[:8] == b"ANGAPLOG" and struct.unpack_from("<QQH", control, 16) == expected_owner,
            "Wrong producer control identity")
    tail = u64(control, 256)
    budget = u64(control, 48)
    require(HEADER_BYTES < tail <= budget, "Committed producer tail exceeds its logical budget")
    observed_count = len(sent)
    starts = []
    if request["mode"] == "fixed":
        require(not indexed and control_size == budget and u64(control, 96) == 0,
                "Fixed comparison does not have its exact single-file reservation")
        ordinal, record_bytes = first_record(control, HEADER_BYTES, sender, request["payload"])
        require(ordinal == 1 and tail == HEADER_BYTES + observed_count * record_bytes,
                "Fixed committed tail does not end after the completed message population")
    else:
        segment_bytes = case["segment_bytes"]
        require(control_size == HEADER_BYTES and indexed and u64(control, 96) == segment_bytes,
                "Segmented comparison did not allocate its expected extents")
        expected_ordinal = 1
        for index in range(len(indexed)):
            name = f"{control_name}.segment-{index}"
            require(name in indexed, "Segment roster has a gap or unexpected provisional file")
            size, prefix, _, _ = indexed[name]
            start = HEADER_BYTES + index * segment_bytes
            require(prefix[:8] == b"ANGASEGM" and struct.unpack_from("<QQH", prefix, 16) == expected_owner and
                    struct.unpack_from("<QQQQQQQQ", prefix, 40) ==
                    (u64(control, 40), device, inode, index, start, size, segment_bytes, budget) and
                    size == min(segment_bytes, budget - start), "Segment header does not match its owner or extent geometry")
            record_start = start + HEADER_BYTES
            ordinal, record_bytes = first_record(prefix, record_start, sender, request["payload"])
            require(ordinal == expected_ordinal and ordinal <= observed_count and record_start + record_bytes <= tail,
                    "Segment first publication is outside the committed population")
            count = (size - HEADER_BYTES) // record_bytes
            if index + 1 == len(indexed):
                count = observed_count - ordinal + 1
                require(tail == record_start + count * record_bytes <= start + size,
                        "Segmented committed tail does not end after the completed message population")
            expected_ordinal += count
            starts.append(ordinal)
        require(expected_ordinal == observed_count + 1, "Segment roster cannot hold the completed publication count")
    metrics = dict(producer_log_files=len(files), producer_log_allocated_bytes=sum(entry["allocated_bytes"] for entry in files),
                   producer_log_file_bytes=sum(entry["file_bytes"] for entry in files), producer_log_committed_tail_bytes=tail)
    if starts:
        rotations = [ordinal for ordinal in starts[1:] if ordinal > case["warmup"]]
        require(rotations, "Measured traffic did not force any segment rotations")
        intervals = [sent[ordinal - 1][4] - sent[ordinal - 1][3] for ordinal in rotations]
        quantiles = source.quantiles(intervals)
        metrics.update(segment_rotations=len(rotations), first_send_in_segment_p99_ns=quantiles["p99_ns"],
                       first_send_in_segment_max_ns=quantiles["maximum_ns"])
    return metrics, starts


def inspect_attempt(directory, manifest, request):
    options = manifest["options"]
    case = workload(options, request)
    snapshot = manifest["build"]
    result = source.validate_attempt(directory, request, case, snapshot["version"], manifest["dependency"],
                                     actor_cpus(options), snapshot["executable"])
    actors = load_json((directory / "actors.json").read_text())
    sent = source.read_samples(directory / "producer-0.samples.bin")
    storage, starts = inspect_storage(directory, request, case, actors, sent)
    intervals = [row[4] - row[3] for row in sent[case["warmup"]:]]
    metrics = dict(verified_messages=result["delivered"], completed_messages_per_second=result["completed_per_second"],
                   delivery_p99_ns=result["per_input"][0]["delivery"]["p99_ns"],
                   send_accept_p99_ns=source.quantiles(intervals)["p99_ns"], **storage)
    if request["offer_rate"]:
        scheduled = []
        for row in source.read_samples(directory / "consumer.samples.bin")[case["warmup"]:]:
            due = actors["t0_ns"] + (row[1] - case["warmup"]) * 1_000_000_000 // request["offer_rate"]
            require(due <= row[2], "Producer offered a frame ahead of schedule")
            scheduled.append(row[3] - due)
        metrics["scheduled_delivery_p99_ns"] = source.quantiles(scheduled)["p99_ns"]
    for role in ("producer-0", "consumer"):
        done = actors["done"][role]
        metrics[role + "_peak_rss_bytes"] = source.integer(done["peak_rss_bytes"], "worker peak RSS", 1)
    return dict(request=request, metrics=metrics, segment_first_ordinals=starts)


def spread(values):
    return dict(median=statistics.median(values), minimum=min(values), maximum=max(values))


def summarize(rows):
    groups = {}
    for row in rows:
        request = row["request"]
        cell = f'{request["payload"]}B-{request["offer_rate"] or "unpaced"}'
        groups.setdefault(cell, {}).setdefault(request["mode"], {})[request["round"]] = row["metrics"]
    summary = {}
    for cell, modes in groups.items():
        summary[cell] = {}
        control = modes["fixed"]
        for mode, rounds in modes.items():
            keys = next(iter(rounds.values())).keys()
            entry = {key: spread([row[key] for row in rounds.values()]) for key in keys}
            if mode == "segmented":
                entry["paired_change_vs_fixed_percent"] = {
                    key: spread([100 * (row[key] / control[index][key] - 1) for index, row in rounds.items()])
                    for key in keys & next(iter(control.values())).keys()
                    if all(row[key] > 0 for row in control.values()) and key.endswith(("_ns", "_per_second"))
                }
            summary[cell][mode] = entry
    return summary


def checkpoint(output, manifest):
    staged = output / "manifest.new.json"
    write_json(staged, manifest)
    staged.replace(output / "manifest.json")


def collect(args):
    options = dict(smoke=args.smoke, cpus=args.cpus)
    cpus = actor_cpus(options)
    require(cpus is None or sys.platform.startswith("linux"), "Explicit actor affinity requires Linux")
    attempts = plan(args.smoke)
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    pending = output / "pending"
    pending.mkdir()
    directory = args.build.resolve()
    snapshot = build.build_snapshot(directory, args.commit)
    manifest = dict(format=FORMAT, complete=False, options=options, build=snapshot, dependency=ipc.pinned_dependency(),
                    host=dict(label=args.host, platform=platform.platform()), tool_sha256=tool_hashes(),
                    raw_sha256={}, attempts=attempts, failures=[], command=sys.argv,
                    started_utc=datetime.now(timezone.utc).isoformat())
    checkpoint(output, manifest)
    rows = []
    for request in attempts:
        # Persist original sidecars on disk until compression and the manifest
        # checkpoint both succeed. An interrupted pack leaves them intact.
        original = pending / f"attempt-{request['attempt']:04d}"
        original.mkdir()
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
            checkpoint(output, manifest)
            shutil.rmtree(original)
        print(f"Retained {request['attempt']}/{len(attempts)} {request['payload']} B "
              f"{request['offer_rate'] or 'unpaced'} {request['mode']}", flush=True)
    pending.rmdir()
    require(snapshot == build.build_snapshot(directory, args.commit) and manifest["tool_sha256"] == tool_hashes(),
            "Build or verifier changed during collection")
    write_json(output / "summary.json", summarize(rows))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    checkpoint(output, manifest)


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    attempts = plan(manifest["options"]["smoke"])
    require(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"] and
            manifest["attempts"] == attempts and manifest["tool_sha256"] == tool_hashes() and
            not (output / "pending").exists(), "Incomplete segmented comparison or changed verifier")
    raw = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in attempts}
    require(raw == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Original attempt set differs from the frozen plan")
    rows = []
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = output / name
        require(sha256(path) == manifest["raw_sha256"][name], "Original attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-segment-replay-") as temporary:
            original = Path(temporary)
            source.extract_attempt(path, original)
            require(load_json((original / "request.json").read_text()) == request, "Original attempt request differs")
            rows.append(inspect_attempt(original, manifest, request))
    summary = summarize(rows)
    require(rows == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()] and
            summary == load_json((output / "summary.json").read_text()), "Reconstructed observations differ")
    print(f"Verified {len(rows)} original producer segmentation attempts", flush=True)
    return manifest, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("--build", type=Path, required=True)
    collection.add_argument("--commit", required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus", nargs=2, type=int, metavar=("PRODUCER", "CONSUMER"))
    collection.add_argument("--smoke", action="store_true")
    collection.add_argument("--output", type=Path, required=True)
    commands.add_parser("verify").add_argument("output", type=Path)
    args = parser.parse_args()
    if args.action == "collect":
        collect(args)
    else:
        verify(args.output)


if __name__ == "__main__":
    main()
