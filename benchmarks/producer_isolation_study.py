#!/usr/bin/env python3
"""Collect and replay matched Step 8.1 order-path isolation attempts."""

import argparse
import csv
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import platform
import re
import signal
from statistics import median
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import source_selection_study as source


FORMAT = "angaria-producer-isolation-v1"
PROFILES = ("records", "bytes", "stall-replace")
ROLES = ("order-producer", "order-consumer", "telemetry-producer", "telemetry-consumer")
MODES = ("control", "pressure")
WARMUP = 256
FULL = 4096
REPEATED_REJECTIONS = 256
SEND_FIELDS = ("phase", "queue_sequence", "publication_sequence", "offered_ns", "accepted_ns", "payload_hash")
RECEIVE_FIELDS = ("phase", "queue_sequence", "publication_sequence", "producer_task", "producer_incarnation",
                  "consumer_incarnation", "offered_ns", "delivery_ns", "ack_ns", "payload_hash")
require, load_json, sha256, write_json = source.require, source.load_json, source.sha256, source.write_json


def phases(profile):
    return ("stalled", "absent", "replacement") if profile == "stall-replace" else ("burst", "exhausted")


def plan(options):
    profiles = options["profiles"]
    require(profiles and len(profiles) == len(set(profiles)) and all(profile in PROFILES for profile in profiles) and
            type(options["messages"]) is int and 1 <= options["messages"] <= 16384 and
            type(options["repetitions"]) is int and 1 <= options["repetitions"] <= 32 and
            type(options["timeout"]) is int and options["timeout"] > 0,
            "Invalid producer isolation plan")
    require(options["cpus"] is None or re.fullmatch(r"\d+(?:,\d+)*", options["cpus"]), "Use comma-separated CPUs")
    requests = []
    for round_index in range(options["repetitions"]):
        offset = round_index % len(profiles)
        order = profiles[offset:] + profiles[:offset]
        if round_index % 2:
            order = order[::-1]
        for position, profile in enumerate(order):
            for mode in MODES if (round_index + position) % 2 == 0 else MODES[::-1]:
                requests.append(dict(attempt=len(requests) + 1, round=round_index + 1, profile=profile, mode=mode))
    return requests


def tool_hashes():
    directory = Path(__file__).resolve().parent
    names = {Path(__file__).name, *(Path(name).name for name in source.SCRIPT_INPUTS)}
    return {name: sha256(directory / name) for name in sorted(names)}


def build_snapshot(executable, commit):
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Use a full candidate revision")
    cache = executable.parent / "CMakeCache.txt"
    settings = source.provenance.cache_values(cache)
    require(settings.get("CMAKE_BUILD_TYPE") == "Release" and settings.get("ANGARIA_ENABLE_DIAGNOSTICS") == "OFF" and
            settings.get("ANGARIA_ENABLE_CACHEGRIND") == "OFF", "Use an uninstrumented Release build")
    root = Path(settings["CMAKE_HOME_DIRECTORY"])
    layout = (root / "VERSION", root / "CMakeLists.txt", root / "benchmarks/producer_isolation_cost.cpp",
              root / "benchmarks/ipc_comparison_support.h", root / "test/native_process.h", root / "test/process_support.h")
    files = sorted([*layout, *root.glob("src/*"), *root.glob("include/angaria/**/*")])
    target = executable.parent / f"CMakeFiles/{executable.name}.dir"
    return dict(commit=commit, version=(root / "VERSION").read_text().strip(), executable=str(executable),
                executable_sha256=sha256(executable), cache_sha256=sha256(cache),
                target_sha256={name: sha256(target / name) for name in ("flags.make", "link.txt")
                               if (target / name).is_file()},
                source_sha256={str(file.relative_to(root)): sha256(file) for file in files if file.is_file()})


def command(build, options, request, session, samples):
    roles = [build["executable"], request["profile"], request["mode"], str(options["messages"]), str(session), str(samples)]
    return ["taskset", "--cpu-list", options["cpus"], *roles] if options["cpus"] is not None else roles


def run_attempt(directory, temporary, manifest, request):
    session = temporary / "s"
    args = command(manifest["build"], manifest["options"], request, session, directory / "samples.csv")
    write_json(directory / "request.json", dict(request=request, argv=args))
    with (directory / "stdout.txt").open("wb") as stdout, (directory / "stderr.txt").open("wb") as stderr:
        process = subprocess.Popen(args, stdout=stdout, stderr=stderr, start_new_session=True)
        timed_out = False
        try:
            process.wait(timeout=manifest["options"]["timeout"])
        except BaseException as failure:
            timed_out = isinstance(failure, subprocess.TimeoutExpired)
            try:
                os.killpg(process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
            process.wait(timeout=10)
            if not timed_out:
                write_json(directory / "result.json", dict(returncode=process.returncode, timed_out=False))
                raise
        finally:
            # An abnormally exited coordinator may leave owned exec workers.
            if process.poll() not in (0, None):
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
    write_json(directory / "result.json", dict(returncode=process.returncode, timed_out=timed_out))


def capacity(state, reservation, records, record_width, used_records):
    expected_bytes = record_width * used_records
    expected = dict(used_bytes=expected_bytes, reserved_bytes=reservation, remaining_bytes=reservation - expected_bytes,
                    used_records=used_records, reserved_records=records, remaining_records=records - used_records)
    require(state == expected and min(expected.values()) >= 0, "Committed occupancy or reserved capacity differs")


def payload_hash(sequence, offered):
    data = struct.pack("<HHIQQQ", 1, 1, 0, sequence, 0, offered)
    data += bytes((sequence + i) & 255 for i in range(32, 64))
    hashed = 14695981039346656037
    for byte in data:
        hashed = ((hashed ^ byte) * 1099511628211) & 0xffffffffffffffff
    return hashed


def read_rows(path, fields):
    with path.open(newline="") as stream:
        reader = csv.DictReader(stream)
        require(tuple(reader.fieldnames or ()) == fields, "Order sidecar columns differ")
        rows = []
        for row in reader:
            require(set(row) == set(fields) and all(value and value.isascii() and value.isdecimal()
                                                    for value in row.values()), "Malformed order sidecar row")
            rows.append({key: int(value) for key, value in row.items()})
        return rows


def validate_order_rows(directory, labels, order_events, identities, count):
    sent = read_rows(directory / "samples-sends.csv", SEND_FIELDS)
    received = read_rows(directory / "samples.csv", RECEIVE_FIELDS)
    require(len(sent) == len(received) == count * len(labels), "Incomplete order sidecars")
    metrics = {}
    previous_accept = previous_ack = 0
    producer, consumer = (identities[role] for role in ROLES[:2])
    for index, label in enumerate(labels):
        window = order_events[label]
        begin = index * count
        send_rows = sent[begin:begin + count]
        receive_rows = received[begin:begin + count]
        delivery, acknowledgment, gaps = [], [], []
        for offset, (send, receive) in enumerate(zip(send_rows, receive_rows, strict=True), 1):
            sequence = WARMUP + begin + offset
            require(send["phase"] == receive["phase"] == index + 1 and
                    send["queue_sequence"] == receive["queue_sequence"] == sequence and
                    send["publication_sequence"] == receive["publication_sequence"] == sequence and
                    receive["producer_task"] == producer["task"] and
                    receive["producer_incarnation"] == producer["incarnation"] and
                    receive["consumer_incarnation"] == consumer["incarnation"], "Order route, claim or sequence differs")
            offered = send["offered_ns"]
            require(offered == receive["offered_ns"] and
                    send["payload_hash"] == receive["payload_hash"] == payload_hash(sequence, offered) and
                    max(previous_accept, window["send_begin_ns"]) <= offered <= send["accepted_ns"] <= window["send_end_ns"] and
                    max(previous_ack, offered, window["receive_begin_ns"]) <= receive["delivery_ns"] <=
                    receive["ack_ns"] <= window["receive_end_ns"], "Order payload or timing fence differs")
            if offset > 1:
                gaps.append(receive["ack_ns"] - previous_ack)
            previous_accept, previous_ack = send["accepted_ns"], receive["ack_ns"]
            delivery.append(receive["delivery_ns"] - offered)
            acknowledgment.append(receive["ack_ns"] - offered)
        elapsed = max(previous_accept, previous_ack) - send_rows[0]["offered_ns"]
        require(elapsed > 0, "No measurable order completion interval")
        metrics[label] = dict(verified_orders=count, throughput_orders_per_second=count * 1_000_000_000 / elapsed,
                              delivery_p99_ns=source.quantiles(delivery)["p99_ns"],
                              acknowledgment_p99_ns=source.quantiles(acknowledgment)["p99_ns"],
                              maximum_acknowledgment_gap_ns=max(gaps, default=0))
    return metrics, received


def verify_attempt(directory, manifest, request):
    build, options = manifest["build"], manifest["options"]
    stored = load_json((directory / "request.json").read_text())
    session, samples = map(Path, stored["argv"][-2:])
    require(stored == dict(request=request, argv=command(build, options, request, session, samples)) and
            session.name == "s" and samples.name == "samples.csv", "Original attempt command differs")
    require(load_json((directory / "result.json").read_text()) == dict(returncode=0, timed_out=False),
            "Unsuccessful producer isolation attempt")
    require(not (directory / "stderr.txt").read_bytes(), "Unexpected benchmark stderr")
    events = [load_json(line) for line in (directory / "stdout.txt").read_text().splitlines()]
    labels = phases(request["profile"])
    stalled = labels[0] == "stalled"
    pressure = request["mode"] == "pressure"
    expected = ["SETUP", "ROLE", "CAPACITY", "ROLE", "ROLE", "CAPACITY", "ROLE", "ORDER_PHASE"]
    if pressure and stalled:
        expected += ["HELD", "QUEUE_FULL", "ORDER_PHASE", "TERMINATED", "ORDER_PHASE", "ROLE",
                     "REISSUED", "TELEMETRY_DRAINED", "ORDER_PHASE"]
    elif pressure:
        expected += ["BURST", "TELEMETRY_DRAINED", "ORDER_PHASE", "EXHAUSTED", "ORDER_PHASE"]
    else:
        expected += ["ORDER_PHASE"] * len(labels)
    require([event["event"] for event in events] == expected + ["CAPACITY", "CAPACITY", "FINISHED"],
            "Original benchmark phase transcript differs")
    setup = events[0]
    width = 1024 if request["profile"] == "bytes" else 64
    require(setup["framework"] == build["version"] and setup["profile"] == request["profile"] and
            setup["mode"] == request["mode"] and setup["orders_per_phase"] == options["messages"] and
            setup["warmup"] == WARMUP and setup["telemetry_payload_bytes"] == width and
            setup["session_high"] + setup["session_low"] > 0 and setup["clock_resolution_ns"] > 0 and
            0 < setup["order_queue"] != setup["telemetry_queue"] > 0 and
            0 < setup["order_source"] != setup["telemetry_source"] > 0, "Session and independent route geometry differ")
    identities = {line["role"]: line for line in events if line["event"] == "ROLE"}
    role_set = set(ROLES) | ({"telemetry-replacement"} if pressure and stalled else set())
    require(set(identities) == role_set and len({entry["pid"] for entry in identities.values()}) == len(role_set) and
            len({identities[role]["task"] for role in ROLES}) == len(ROLES) and
            all(min(identities[role][field] for field in ("pid", "task", "incarnation", "timestamp_ns")) > 0
                for role in role_set), "Distinct native Task owners differ")
    order_events = {line["phase"]: line for line in events if line["event"] == "ORDER_PHASE"}
    require(tuple(order_events) == ("warmup", *labels), "Measured order phases differ")
    previous_close = 0
    for window in order_events.values():
        require(previous_close <= window["dispatched_ns"] <= window["send_begin_ns"] <=
                window["send_end_ns"] <= window["collected_ns"] and window["dispatched_ns"] <=
                window["receive_begin_ns"] <= window["receive_end_ns"] <= window["collected_ns"],
                "Order phase wall interval differs")
        previous_close = window["collected_ns"]
    counts = options["messages"]
    phase_results, orders = validate_order_rows(directory, labels, order_events, identities, counts)

    capacities = {(line["role"], line["checkpoint"]): line["capacity"]
                  for line in events if line["event"] == "CAPACITY"}
    require(set(capacities) == {(role, step) for role in (ROLES[0], ROLES[2]) for step in ("initial", "final")},
            "Producer capacity checkpoints differ")
    order_records = WARMUP + counts * len(labels)
    order_reserve = order_records + 64
    telemetry_reserve = 2 * FULL if width == 1024 else FULL
    telemetry_record_width = ((128 + 32 + width + 63) // 64) * 64
    telemetry_area = (FULL * telemetry_record_width + 64 if width == 1024 else
                      2 * FULL * telemetry_record_width)
    telemetry_records = (2 if stalled else FULL) if pressure else 0
    for checkpoint, records in (("initial", 0), ("final", order_records)):
        capacity(capacities[(ROLES[0], checkpoint)], order_reserve * 256, order_reserve, 256, records)
    for checkpoint, records in (("initial", 0), ("final", telemetry_records)):
        capacity(capacities[(ROLES[2], checkpoint)], telemetry_area, telemetry_reserve, telemetry_record_width, records)

    def overlapping(begin, end, phase):
        return sum(row["phase"] == labels.index(phase) + 1 and begin <= row["ack_ns"] <= end for row in orders)

    telemetry = dict(final_capacity=capacities[(ROLES[2], "final")])
    if pressure:
        by_event = {entry["event"]: entry for entry in events}
        drain = by_event["TELEMETRY_DRAINED"]
        publisher = identities[ROLES[2]]
        require(0 < drain["begin_ns"] < drain["end_ns"] and
                drain["producer_task"] == publisher["task"] and drain["producer_incarnation"] == publisher["incarnation"] and
                drain["confirmed_ack"] == drain["last_publication_sequence"] == telemetry_records,
                "Telemetry acknowledgment and publication evidence differs")
        if stalled:
            full, held, reissued = (by_event[name] for name in ("QUEUE_FULL", "HELD", "REISSUED"))
            ending = by_event["TERMINATED"]
            original, replacement = (identities[role] for role in (ROLES[3], "telemetry-replacement"))
            for record, owner in ((held, original), (reissued, replacement)):
                require(record["sequence"] == record["publication_sequence"] == 1 and
                        record["producer_task"] == publisher["task"] and
                        record["producer_incarnation"] == publisher["incarnation"] and
                        record["consumer_incarnation"] == owner["incarnation"], "Retained telemetry delivery identity differs")
            require(ending["pid"] == original["pid"] and ending["signal"] == "SIGKILL" and
                    original["task"] == replacement["task"] and replacement["incarnation"] > original["incarnation"] and
                    0 < held["timestamp_ns"] <= full["begin_ns"] <= full["end_ns"] <=
                    order_events["stalled"]["dispatched_ns"] <= order_events["stalled"]["collected_ns"] <=
                    ending["begin_ns"] <= ending["reaped_ns"] <= order_events["absent"]["dispatched_ns"] <=
                    order_events["absent"]["collected_ns"] <= replacement["timestamp_ns"] <=
                    order_events["replacement"]["dispatched_ns"] <= drain["begin_ns"] <=
                    reissued["timestamp_ns"] <= drain["end_ns"] <= order_events["replacement"]["collected_ns"] and
                    full["accepted"] == 2 and full["rejected"] == 1, "Held, killed, absent and replacement fences differ")
            require(full["capacity"] == telemetry["final_capacity"], "QueueFull or consumer replacement changed producer occupancy")
            telemetry.update(queue_full=1, telemetry_confirmed_ack=drain["confirmed_ack"],
                             replacement_ns=drain["end_ns"] - drain["begin_ns"],
                             replacement_overlap_orders=overlapping(drain["begin_ns"], drain["end_ns"], "replacement"))
        else:
            burst, exhausted = (by_event[name] for name in ("BURST", "EXHAUSTED"))
            capacity(burst["early"], telemetry_area, telemetry_reserve, telemetry_record_width, FULL // 2)
            require(burst["full"] == exhausted["capacity"] == telemetry["final_capacity"] and
                    (0 < burst["full"]["remaining_bytes"] < telemetry_record_width and burst["full"]["remaining_records"] > 0
                     if width == 1024 else burst["full"]["remaining_records"] == 0 and
                     burst["full"]["remaining_bytes"] >= telemetry_record_width),
                    "The intended byte or record limit did not exhaust first")
            require(0 < burst["begin_ns"] <= burst["log_full_ns"] <= order_events["burst"]["collected_ns"] and
                    drain["end_ns"] <= order_events["burst"]["collected_ns"] <=
                    order_events["exhausted"]["dispatched_ns"] <= exhausted["begin_ns"] <=
                    exhausted["end_ns"] <= order_events["exhausted"]["collected_ns"] and
                    burst["accepted"] == FULL and burst["rejected"] == 1 and
                    exhausted["log_full_rejections"] == REPEATED_REJECTIONS, "Burst or terminal LogFull fences differ")
            overlap = overlapping(burst["begin_ns"], burst["log_full_ns"], "burst")
            require(overlap > 0, "No verified orders completed during the live telemetry burst")
            telemetry.update(telemetry_confirmed_ack=drain["confirmed_ack"], burst_overlap_orders=overlap,
                             early_capacity=burst["early"],
                             log_full=1 + REPEATED_REJECTIONS,
                             exhausted_overlap_orders=overlapping(exhausted["begin_ns"], exhausted["end_ns"], "exhausted"))
    return dict(request=request, phases=phase_results, telemetry=telemetry,
                order_final_capacity=capacities[(ROLES[0], "final")])


def spread(values):
    return dict(median=median(values), minimum=min(values), maximum=max(values))


def summarize(reports, options):
    results = {}
    for profile in options["profiles"]:
        cases = results[profile] = {}
        for label in phases(profile):
            modes = cases[label] = {}
            selected = {mode: [row["phases"][label] for row in reports if row["request"]["profile"] == profile and
                               row["request"]["mode"] == mode] for mode in MODES}
            for metric in ("throughput_orders_per_second", "delivery_p99_ns", "acknowledgment_p99_ns",
                           "maximum_acknowledgment_gap_ns"):
                modes[metric] = {mode: spread([row[metric] for row in selected[mode]]) for mode in MODES}
                change = [100 * (load[metric] / quiet[metric] - 1) for quiet, load in
                          zip(selected["control"], selected["pressure"], strict=True) if quiet[metric] > 0]
                modes[metric]["paired_percent"] = spread(change) if len(change) == len(selected["control"]) else None
    return dict(format=FORMAT, attempts=len(reports), profiles=results)


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    requests = plan(manifest["options"])
    require(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"] and
            manifest["attempts"] == requests and manifest["tool_sha256"] == tool_hashes(),
            "Incomplete or changed producer isolation cohort")
    expected = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in requests}
    require(expected == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Raw producer isolation attempt population differs")
    reports = []
    for request in requests:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        archive = output / name
        require(sha256(archive) == manifest["raw_sha256"][name], "Raw producer isolation attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-isolation-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(archive, directory)
            reports.append(verify_attempt(directory, manifest, request))
    require(reports == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "The reconstructed reports differ from the retained observations")
    require(summarize(reports, manifest["options"]) == load_json((output / "summary.json").read_text()),
            "The reconstructed summary differs from the published observations")
    print(f"Verified {len(reports)} original producer isolation attempts", flush=True)
    return manifest, reports


def collect(args):
    options = dict(profiles=args.profiles, repetitions=args.repetitions, messages=args.messages, timeout=args.timeout,
                   cpus=args.cpus)
    requests = plan(options)
    build = build_snapshot(args.executable.resolve(), args.commit)
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    manifest = dict(format=FORMAT, complete=False, options=options, host=dict(label=args.host, platform=platform.platform()),
                    build=build, attempts=requests, tool_sha256=tool_hashes(), raw_sha256={}, failures=[],
                    started_utc=datetime.now(timezone.utc).isoformat(), command=sys.argv)
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in requests:
        with tempfile.TemporaryDirectory(prefix="aiso-", dir="/tmp") as temporary:
            directory = Path(temporary) / "evidence"
            directory.mkdir()
            try:
                run_attempt(directory, Path(temporary), manifest, request)
                report = verify_attempt(directory, manifest, request)
                reports.append(report)
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(report, sort_keys=True, allow_nan=False) + "\n")
            except BaseException as failure:
                manifest["failures"].append(dict(request=request, error=repr(failure)))
                (directory / "failure.txt").write_text(repr(failure) + "\n")
                raise
            finally:
                name, digest = source.archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][name] = digest
                write_json(output / "manifest.json", manifest)
        print(f"Retained {request['attempt']}/{len(requests)} {request['profile']} {request['mode']}", flush=True)
    require(build == build_snapshot(args.executable.resolve(), args.commit) and
            manifest["tool_sha256"] == tool_hashes(), "The executable, source or verifier changed during collection")
    write_json(output / "summary.json", summarize(reports, options))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("executable", type=Path)
    collection.add_argument("output", type=Path)
    collection.add_argument("--commit", required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus")
    collection.add_argument("--profiles", nargs="+", choices=PROFILES, default=list(PROFILES))
    collection.add_argument("--repetitions", type=int, default=4)
    collection.add_argument("--messages", type=int, default=4096)
    collection.add_argument("--timeout", type=int, default=35)
    commands.add_parser("verify").add_argument("output", type=Path)
    args = parser.parse_args()
    if args.action == "collect":
        collect(args)
    else:
        verify(args.output.resolve())


if __name__ == "__main__":
    main()
