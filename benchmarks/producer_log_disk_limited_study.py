#!/usr/bin/env python3
"""Collect and replay matched disk-limited producer transport and memory runs."""

import argparse
from datetime import datetime, timezone
from pathlib import Path
import json
import platform
import shutil
import struct
import sys
import tempfile

sys.dont_write_bytecode = True
import backlog_sweep as build
import producer_log_segment_study as segmented
import run_ipc_comparison as ipc
import source_selection_study as source

FORMAT = "angaria-disk-limited-producer-study-v1"
CELLS = ((64, 0), (1024, 0), (1024, 100_000))
MODES = ("fixed", "segmented", "disk-limited", "nanomsg")
SEGMENT_BYTES = segmented.SEGMENT_BYTES
HEADER_BYTES = segmented.HEADER_BYTES
INDEX_ROW = struct.Struct("<5Q")
LEGACY_PRODUCER_LOG_FORMAT = (3, 2)
require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256


def plan(options):
    cohort = options["cohort"]
    require(cohort in ("smoke", "comparison", "long"), "Unknown disk-limited cohort")
    cells = ((1024, 0),) if cohort == "long" else CELLS
    modes = ("segmented", "disk-limited") if cohort == "long" else MODES
    rounds = {"smoke": 1, "comparison": 4, "long": 2}[cohort]
    attempts = []
    for round_index in range(rounds):
        for payload, rate in (cells if round_index % 2 == 0 else cells[::-1]):
            offset = (cells.index((payload, rate)) + round_index) % len(modes)
            order = modes[offset:] + modes[:offset]
            for position, mode in enumerate(order, 1):
                attempts.append(dict(attempt=len(attempts) + 1, round=round_index + 1, position=position,
                                     mode=mode, profile="nanomsg" if mode == "nanomsg" else "strict-none",
                                     payload=payload, offer_rate=rate))
    return attempts


def workload(options, request):
    smoke = options["cohort"] == "smoke"
    long = options["cohort"] == "long"
    values = dict(inputs=1, layout="distinct", payload_bytes=request["payload"],
                  messages=1024 if smoke else (262144 if long else 16384), warmup=64 if smoke else 2048,
                  budget_ms=120000 if long else 30000, ring_slots=8 if long else 64, storage_snapshot=1)
    if request["mode"] in ("segmented", "disk-limited"):
        values["segment_bytes"] = SEGMENT_BYTES
    if request["mode"] == "disk-limited":
        values["disk_limited"] = 1
    if long:
        values["memory_study"] = 1
    if request["offer_rate"]:
        values["offer_rate"] = request["offer_rate"]
    return values


def tool_hashes(verifier_driver=None):
    directory = Path(__file__).resolve().parent
    hashes = {**segmented.tool_hashes(), Path(__file__).name: sha256(directory / Path(__file__).name)}
    if verifier_driver is not None:
        hashes[verifier_driver.name] = sha256(verifier_driver)
    return hashes


def disk_storage(directory, request, actors, sent, *, producer_log_format=LEGACY_PRODUCER_LOG_FORMAT):
    entries = load_json((directory / "producer-0.samples.storage.json").read_text())["files"]
    sender = actors["ready"]["producer-0"]
    control_name = f'producer-{sender["task"]}.messages.ang'
    owner = (sender["session_high"], sender["session_low"], sender["task"])
    by_name = {entry["name"]: entry for entry in entries}
    require(len(entries) == len(by_name) and control_name in by_name, "Missing or duplicate disk storage file")
    control_file = by_name.pop(control_name)
    control = bytes.fromhex(control_file["prefix_hex"])
    require(len(control) == control_file["file_bytes"] == HEADER_BYTES and control[:8] == b"ANGAPLOG" and
            struct.unpack_from("<HHI", control, 8) == (*producer_log_format, HEADER_BYTES) and
            struct.unpack_from("<QQH", control, 16) == owner,
            "Disk producer control file shape or identity differs")
    catalog, address_bound, publication_bound = struct.unpack_from("<3Q", control, 40)
    require(address_bound == (1 << 63) - 64 and publication_bound == (address_bound - HEADER_BYTES) // 192 and
            segmented.u64(control, 72) == (1 | 32 | 64) and segmented.u64(control, 96) == SEGMENT_BYTES,
            "Disk producer control file feature bits or address bounds differ")
    tail = segmented.u64(control, 256)
    if producer_log_format == (3, 3):
        require(tuple(segmented.u64(control, offset) for offset in (512, 768, 1024)) == (1, 0, 0),
                "Disk growth unexpectedly reclaimed retained history")
    record_bytes = (160 + request["payload"] + 63) // 64 * 64
    records_per_data = (SEGMENT_BYTES - HEADER_BYTES) // record_bytes
    rows_per_index = (SEGMENT_BYTES - HEADER_BYTES) // INDEX_ROW.size
    records = len(sent)
    data_count = (records - 1) // records_per_data + 1
    index_count = (records - 1) // rows_per_index + 1
    require(len(by_name) == data_count + index_count, "Wrong number of committed disk data or index extents")
    last_start = HEADER_BYTES + (data_count - 1) * SEGMENT_BYTES + HEADER_BYTES
    require(tail == last_start + (1 + (records - 1) % records_per_data) * record_bytes and tail <= address_bound,
            "Disk producer committed byte tail differs")

    def extent(kind, index, start, magic):
        name = f"{control_name}.{kind}-{index}"
        require(name in by_name, "Missing original disk extent " + name)
        entry = by_name[name]
        prefix = bytes.fromhex(entry["prefix_hex"])
        require(entry["file_bytes"] == SEGMENT_BYTES and len(prefix) == segmented.PREFIX_BYTES and prefix[:8] == magic and
                struct.unpack_from("<HHI", prefix, 8) == (1, 0, HEADER_BYTES) and
                struct.unpack_from("<QQH", prefix, 16) == owner and
                struct.unpack_from("<8Q", prefix, 40) == (catalog, control_file["device"], control_file["inode"],
                                                          index, start, SEGMENT_BYTES, SEGMENT_BYTES, address_bound),
                "Disk extent prefix differs from its control file " + name)
        return prefix

    data_first = []
    for index in range(data_count):
        start = HEADER_BYTES + index * SEGMENT_BYTES
        prefix = extent("segment", index, start, b"ANGASEGM")
        ordinal, length = segmented.first_record(prefix, start + HEADER_BYTES, sender, request["payload"])
        require(ordinal == 1 + index * records_per_data and length == record_bytes, "Disk data extent starts at the wrong record")
        data_first.append(ordinal)
    index_first = []
    for index in range(index_count):
        first = 1 + index * rows_per_index
        prefix = extent("index", index, first, b"ANGAINDX")
        index_first.append(first)
        for ordinal in range(first, min(first + (len(prefix) - HEADER_BYTES) // INDEX_ROW.size, records + 1)):
            entry = INDEX_ROW.unpack_from(prefix, HEADER_BYTES + (ordinal - first) * INDEX_ROW.size)
            segment, within = divmod(ordinal - 1, records_per_data)
            offset = HEADER_BYTES + segment * SEGMENT_BYTES + HEADER_BYTES + within * record_bytes
            sent_row = sent[ordinal - 1]
            require(entry == (sent_row[6], sent_row[5], offset, offset + record_bytes, sent_row[1]),
                    "Disk index row does not refer to the verified committed publication")
    metrics = dict(producer_log_files=len(entries), producer_log_committed_tail_bytes=tail,
                   producer_log_file_bytes=sum(entry["file_bytes"] for entry in entries),
                   producer_log_allocated_bytes=sum(source.integer(entry["allocated_bytes"], "allocated bytes")
                                                    for entry in entries),
                   disk_index_files=index_count, disk_index_file_bytes=index_count * SEGMENT_BYTES)
    return metrics, data_first, index_first


def memory_observations(directory, case, actors, producer, consumer, request):
    checkpoints = [point * case["messages"] // 4 for point in range(5)]
    result = {}
    for name, rows, completion_field in (("producer-0", producer, 4), ("consumer", consumer, 4)):
        done = actors["done"][name]
        observed = load_json((directory / f"{name}.samples.memory.json").read_text())
        require([sample["completed"] for sample in observed] == checkpoints, "Wrong memory sampling intervals")
        before = done["phase_start_ns"]
        prior_peak = 0
        for index, (sample, checkpoint) in enumerate(zip(observed, checkpoints)):
            require(set(sample) == {"completed", "at_ns", "rss_bytes", "peak_rss_bytes"}, "Wrong memory sample fields")
            at = source.integer(sample["at_ns"], "resident sample clock", 1)
            resident = source.integer(sample["rss_bytes"], "current resident bytes", 1)
            peak = source.integer(sample["peak_rss_bytes"], "maximum resident bytes", 1)
            require(resident > 0 and peak >= prior_peak and before <= at <= done["phase_end_ns"], "Invalid memory sample")
            if checkpoint:
                require(rows[case["warmup"] + checkpoint - 1][completion_field] <= at, "Memory observed before its sample was completed")
            if index != len(checkpoints) - 1:
                require(at <= rows[case["warmup"] + checkpoint][completion_field], "Memory observed after the next sample completed")
            before, prior_peak = at, peak
        require(prior_peak <= done["peak_rss_bytes"], "Final actor peak differs from observed peak")
        result[name] = observed

    historical = None
    if request["mode"] != "nanomsg":
        historical = load_json((directory / "producer-0.samples.history.json").read_text())
        require(set(historical) == {"restart_ns", "oldest_lookup_ns", "archive_capture_ns", "first_replay_ns",
                                    "oldest_sequence", "replacement_incarnation", "peak_rss_bytes"},
                "Wrong historical probe fields")
        require(historical["oldest_sequence"] == 1 and
                historical["replacement_incarnation"] > actors["ready"]["producer-0"]["incarnation"] and
                historical["peak_rss_bytes"] >= actors["done"]["producer-0"]["peak_rss_bytes"],
                "Historical probe did not use a replacement writer")
        for field in ("restart_ns", "oldest_lookup_ns", "archive_capture_ns", "first_replay_ns"):
            source.integer(historical[field], field)
    return result, historical


def inspect_attempt(directory, manifest, request, *, producer_log_format=LEGACY_PRODUCER_LOG_FORMAT):
    options, build_snapshot = manifest["options"], manifest["build"]
    case = workload(options, request)
    result = source.validate_attempt(directory, request, case, build_snapshot["version"], manifest["dependency"],
                                     segmented.actor_cpus(options), build_snapshot["executable"])
    actors = load_json((directory / "actors.json").read_text())
    sent = source.read_samples(directory / "producer-0.samples.bin")
    received = source.read_samples(directory / "consumer.samples.bin")
    warmup = case["warmup"]
    index_first = []
    if request["mode"] == "disk-limited":
        storage, data_first, index_first = disk_storage(
            directory, request, actors, sent, producer_log_format=producer_log_format)
    else:
        storage, data_first = segmented.inspect_storage(directory, request, case, actors, sent)
    accepts = [row[4] - row[3] for row in sent[warmup:]]
    end_to_end = [row[3] - row[2] for row in received[warmup:]]
    metrics = dict(verified_messages=result["delivered"], completed_messages_per_second=result["completed_per_second"],
                   delivery_p99_ns=result["per_input"][0]["delivery"]["p99_ns"],
                   send_accept_p99_ns=source.quantiles(accepts)["p99_ns"],
                   cpu_ns_per_publication=result["local_window_cpu_ns_per_publication"], **storage)
    data_rotations = [ordinal - warmup - 1 for ordinal in data_first[1:] if ordinal > warmup]
    index_rotations = [ordinal - warmup - 1 for ordinal in index_first[1:] if ordinal > warmup]
    for name, rotations in (("segment", data_rotations), ("index", index_rotations)):
        if rotations:
            metrics[name + "_rotations"] = len(rotations)
            metrics["first_" + name + "_send_p99_ns"] = source.quantiles([accepts[index] for index in rotations])["p99_ns"]
    boundaries = set(data_rotations + index_rotations)
    if boundaries:
        metrics["between_rotations_send_p99_ns"] = source.quantiles(
            [latency for index, latency in enumerate(accepts) if index not in boundaries])["p99_ns"]
        metrics["rotation_delivery_p99_ns"] = source.quantiles([end_to_end[index] for index in boundaries])["p99_ns"]
    if request["offer_rate"]:
        scheduled = []
        for row in received[warmup:]:
            due = actors["t0_ns"] + (row[1] - warmup) * 1_000_000_000 // request["offer_rate"]
            require(due <= row[2], "A producer offered ahead of schedule")
            scheduled.append(row[3] - due)
        metrics["scheduled_delivery_p99_ns"] = source.quantiles(scheduled)["p99_ns"]
    for role in ("producer-0", "consumer"):
        metrics[role + "_peak_rss_bytes"] = source.integer(actors["done"][role]["peak_rss_bytes"], "worker peak RSS", 1)
    memory, historical, intervals = None, None, None
    if case.get("memory_study"):
        memory, historical = memory_observations(directory, case, actors, sent, received, request)
        before = actors["t0_ns"]
        intervals = []
        for part in range(4):
            first, end = (part * case["messages"] // 4, (part + 1) * case["messages"] // 4)
            complete = max(sent[warmup + end - 1][4], received[warmup + end - 1][4])
            intervals.append(dict(first=first + 1, last=end,
                                  completed_messages_per_second=(end - first) * 1_000_000_000 / (complete - before),
                                  delivery_p99_ns=source.quantiles(end_to_end[first:end])["p99_ns"]))
            before = complete
    return dict(request=request, metrics=metrics, segment_first_ordinals=data_first, index_first_ordinals=index_first,
                memory=memory, historical=historical, intervals=intervals)


def summarize(rows):
    groups = {}
    for row in rows:
        request = row["request"]
        cell = f'{request["payload"]}B-{request["offer_rate"] or "unpaced"}'
        groups.setdefault(cell, {}).setdefault(request["mode"], {})[request["round"]] = row["metrics"]
    summary = {}
    for cell, modes in groups.items():
        summary[cell] = {}
        baseline = modes["segmented"]
        for mode, rounds in modes.items():
            common_metrics = set.intersection(*(set(metrics) for metrics in rounds.values()))
            current = {key: segmented.spread([row[key] for row in rounds.values()]) for key in common_metrics}
            if mode == "disk-limited":
                current["paired_change_vs_segmented_percent"] = {
                    key: segmented.spread([100 * (metrics[key] / baseline[index][key] - 1)
                                           for index, metrics in rounds.items()])
                    for key in common_metrics if key.endswith(("_ns", "_per_second", "_bytes")) and
                    all(reference.get(key, 0) > 0 for reference in baseline.values())
                }
            summary[cell][mode] = current
    return summary


def collect(args, *, producer_log_format=LEGACY_PRODUCER_LOG_FORMAT, verifier_driver=None):
    options = dict(cohort=args.cohort, cpus=args.cpus)
    cpus = segmented.actor_cpus(options)
    require(cpus is None or sys.platform.startswith("linux"), "Explicit actor affinity requires Linux")
    attempts = plan(options)
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    pending = output / "pending"
    pending.mkdir()
    directory = args.build.resolve()
    snapshot = build.build_snapshot(directory, args.commit)
    manifest = dict(format=FORMAT, complete=False, options=options, build=snapshot, dependency=ipc.pinned_dependency(),
                    host=dict(label=args.host, platform=platform.platform()),
                    tool_sha256=tool_hashes(verifier_driver),
                    raw_sha256={}, attempts=attempts, failures=[], command=sys.argv,
                    started_utc=datetime.now(timezone.utc).isoformat())
    segmented.checkpoint(output, manifest)
    rows = []
    for request in attempts:
        original = pending / f"attempt-{request['attempt']:04d}"
        original.mkdir()
        write_json(original / "request.json", request)
        try:
            source.execute(snapshot["executable"], request, workload(options, request), original,
                           180 if args.cohort == "long" else 45, 25, cpus)
            row = inspect_attempt(original, manifest, request, producer_log_format=producer_log_format)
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
            segmented.checkpoint(output, manifest)
            shutil.rmtree(original)
        print(f"Retained {request['attempt']}/{len(attempts)} {request['payload']} B "
              f"{request['offer_rate'] or 'unpaced'} {request['mode']}", flush=True)
    pending.rmdir()
    require(snapshot == build.build_snapshot(directory, args.commit) and
            manifest["tool_sha256"] == tool_hashes(verifier_driver),
            "The build or replay tools changed during collection")
    write_json(output / "summary.json", summarize(rows))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    segmented.checkpoint(output, manifest)


def verify(output, *, producer_log_format=LEGACY_PRODUCER_LOG_FORMAT, verifier_driver=None):
    manifest = load_json((output / "manifest.json").read_text())
    attempts = plan(manifest["options"])
    require(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"] and
            manifest["attempts"] == attempts and manifest["tool_sha256"] == tool_hashes(verifier_driver) and
            not (output / "pending").exists(), "Incomplete collection or changed verification tools")
    raw = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in attempts}
    require(raw == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Original attempt set differs from the frozen plan")
    rows = []
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = output / name
        require(sha256(path) == manifest["raw_sha256"][name], "Original attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-disk-limited-replay-") as temporary:
            original = Path(temporary)
            source.extract_attempt(path, original)
            require(load_json((original / "request.json").read_text()) == request, "Original attempt request differs")
            rows.append(inspect_attempt(original, manifest, request, producer_log_format=producer_log_format))
    summary = summarize(rows)
    require(rows == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()] and
            summary == load_json((output / "summary.json").read_text()), "Reconstructed observations differ")
    print(f"Verified {len(rows)} original disk-limited producer attempts", flush=True)
    return manifest, summary, rows


def main(*, producer_log_format=LEGACY_PRODUCER_LOG_FORMAT, verifier_driver=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("--build", type=Path, required=True)
    collection.add_argument("--commit", required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus", nargs=2, type=int, metavar=("PRODUCER", "CONSUMER"))
    collection.add_argument("--cohort", choices=("smoke", "comparison", "long"), required=True)
    collection.add_argument("--output", type=Path, required=True)
    commands.add_parser("verify").add_argument("output", type=Path)
    args = parser.parse_args()
    if args.action == "collect":
        collect(args, producer_log_format=producer_log_format, verifier_driver=verifier_driver)
    else:
        verify(args.output, producer_log_format=producer_log_format, verifier_driver=verifier_driver)


if __name__ == "__main__":
    main()
