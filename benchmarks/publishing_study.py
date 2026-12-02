#!/usr/bin/env python3
"""Collect and reconstruct native Publishing IPC studies.

One logical publication completes when every required consumer verifies its
bytes. Required also records the last processing acknowledgment. The
nanomsg adapter uses one copying PUSH/PULL pair per destination and reports
its byte buffers, which do not implement Angaria's logical credit rule.
"""
import argparse
from datetime import datetime, timezone
from itertools import permutations
import json
import math
import os
from pathlib import Path
import shutil
import statistics
import struct
import subprocess
import sys
import tarfile
import tempfile
import time

sys.dont_write_bytecode = True
import producer_log_append_study as common
import recorded_connection_study as provenance
import run_ipc_comparison as ipc
import source_selection_study as source

ROOT = Path(__file__).resolve().parents[1]
PROFILES = ("native-required", "native-none", "nanomsg")
PARTIAL_PROFILES = ("partial-required", "partial-none")
DESTINATIONS = (1, 2, 4, 8)
PAYLOADS = (64, 256, 1024)
(SEQUENCE, SCHEDULED, LOGICAL, CALL_BEGIN, CALL_END, COMPLETE, ACK,
 PUBLICATION, INCARNATION, QUEUE_SEQUENCE, HASH, RETRIES, API_NS, DESTINATION, ID_BEGIN, ID_END, SUCCESS_NS) = range(17)
ROW = struct.Struct("<17Q")
SCRIPT_INPUTS = ("benchmarks/publishing_study.py", "benchmarks/source_selection_study.py",
                 "benchmarks/producer_log_append_study.py", "benchmarks/recorded_connection_study.py",
                 "benchmarks/run_ipc_comparison.py", "benchmarks/run_native.py")
require, load_json, write_json, sha256 = common.require, common.load_json, common.write_json, common.sha256


def plan_partial(messages, budget_ms):
    require(1 <= messages <= 16384, "Partial burst must fit the reserved active Queue capacity")
    base = dict(destinations=4, payload_bytes=256, history=0, warmup=1, messages=messages, budget_ms=budget_ms,
                credits=messages + 1, pause_at=0, pause_ms=0, held_destinations=0, allow_loss=0)
    cases = {
        "partial-complete": base,
        "partial-mixed": dict(base, held_destinations=1),
        "partial-mixed-allowloss": dict(base, held_destinations=1, allow_loss=1),
        "partial-all-rejected": dict(base, held_destinations=4),
    }
    attempts = []
    names = tuple(cases)
    for index in range(6):
        for offset in range(len(cases)):
            case = names[(index + offset) % len(cases)]
            profiles = PARTIAL_PROFILES if (index + names.index(case)) % 2 == 0 else PARTIAL_PROFILES[::-1]
            for position, profile in enumerate(profiles, 1):
                attempts.append(dict(attempt=len(attempts) + 1, case=case, profile=profile,
                                     round=index + 1, position=position))
    return cases, attempts


def plan(destinations=DESTINATIONS, payloads=PAYLOADS, history=8192, warmup=4096,
         messages=16384, pressure=True, budget_ms=30000, partial=False, paired=False):
    require(destinations and len(set(destinations)) == len(destinations) and set(destinations) <= set(DESTINATIONS),
            "Invalid destination-count matrix")
    require(payloads and len(set(payloads)) == len(payloads) and set(payloads) <= set(PAYLOADS),
            "Invalid payload-size matrix")
    require(all(type(x) is int for x in (history, warmup, messages, budget_ms)) and
            0 <= history <= 65536 and 0 <= warmup <= 65536 and 1 <= messages <= 65536 and 20 < budget_ms <= 120000,
            "Invalid bounded cohort")
    if partial:
        require(not paired, "Partial measurement requires one revision")
        return plan_partial(messages, budget_ms)
    require(not pressure or messages >= 4096, "The pressure pause requires 4,096 measured messages")
    base = dict(history=history, warmup=warmup, messages=messages, budget_ms=budget_ms,
                credits=8, pause_at=0, pause_ms=0)
    cases = {f"main-d{count}-p{size}": dict(base, destinations=count, payload_bytes=size)
             for count in destinations for size in payloads}
    if pressure:
        cases["one-credit-d4-p256"] = dict(base, destinations=4, payload_bytes=256, credits=1)
        cases["paused-consumer-d4-p256"] = dict(base, destinations=4, payload_bytes=256, pause_at=4096, pause_ms=20)
    attempts = []
    orders = tuple(permutations(PROFILES))
    for index, key in enumerate(cases):
        for round_index in range(len(orders)):
            order = orders[(index + round_index) % len(orders)]
            for position, profile in enumerate(order, 1):
                request = dict(case=key, profile=profile, round=round_index + 1, position=position)
                if paired:
                    revisions = ("baseline", "candidate")
                    if (index + round_index) % 2:
                        revisions = revisions[::-1]
                    for revision in revisions:
                        attempts.append(dict(request, attempt=len(attempts) + 1, revision=revision))
                else:
                    attempts.append(dict(request, attempt=len(attempts) + 1))
    return cases, attempts


def worker_names(case):
    return ("producer", *[f"consumer-{actor}" for actor in range(1, case["destinations"] + 1)])


def actor_number(worker):
    return int(worker.split("-")[-1]) if worker.startswith("consumer-") else 0


def command(binary, role, profile, case, session, output=None, actor=0):
    args = [str(binary), "--role", role, "--profile", profile, "--directory", str(session), "--actor", str(actor)]
    for name, value in case.items():
        args += ["--" + name.replace("_", "-"), str(value)]
    if output is not None:
        args += ["--output", str(output)]
    return args


def session_storage(session, setup_event, output, phase):
    log_name = setup_event.get("producer_log")
    committed = 0
    if log_name is not None:
        require(log_name == Path(log_name).name, "Invalid producer log path")
        path = session / log_name
        require(path.stat().st_size == setup_event["reserved_producer_bytes"], "Producer reservation differs")
        # Fixed native format 3 tail word. The writer waits at the control
        # barrier; pread observes the committed value through the same file.
        with path.open("rb") as stream:
            stream.seek(256)
            raw = stream.read(8)
        (output / (phase + ".tail.bin")).write_bytes(raw)
        committed, = struct.unpack("<Q", raw)
    file_stats = [path.stat() for path in session.iterdir() if path.is_file()]
    return dict(producer_committed_bytes=committed, session_file_bytes=sum(item.st_size for item in file_stats),
                session_allocated_bytes=sum(item.st_blocks * 512 for item in file_stats))


def run_setup(workers, args, timeout):
    output = workers.directory
    write_json(output / "setup.command.json", args)
    # Open the original transcripts before launching so a timeout retains
    # everything written by the setup process, including partial messages.
    with (output / "setup.stdout.txt").open("wb") as stdout, (output / "setup.stderr.txt").open("wb") as stderr:
        process = subprocess.Popen(args, stdout=stdout, stderr=stderr)
        workers.record(dict(kind="start", worker="setup", pid=process.pid, argv=args, observed_ns=ipc.clock_ns()))
        try:
            process.wait(timeout=timeout)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait(timeout=10)
            workers.record(dict(kind="exit", worker="setup", returncode=process.returncode, observed_ns=ipc.clock_ns()))
    require(process.returncode == 0, "Setup failed; original output retained")
    setup = load_json((output / "setup.stdout.txt").read_text())
    require(setup.get("event") == "SETUP" and setup.get("pid") == process.pid, "Setup identity/result differs")
    return setup


def execute(binary, request, case, output, timeout, lead_ms, cpus):
    workers = source.Workers(output, timeout)
    try:
        with tempfile.TemporaryDirectory(prefix="apub-", dir="/tmp") as temporary:
            session = Path(temporary) / "s"
            setup = run_setup(workers, command(binary, "setup", request["profile"], case, session), timeout)
            names = worker_names(case)
            for name in (*names[1:], names[0]):
                actor = actor_number(name)
                arguments = command(binary, "consumer" if actor else "producer", request["profile"], case,
                                    session, output / (name + ".bin"), actor)
                if cpus is not None:
                    arguments = ["taskset", "--cpu-list", str(cpus[actor]), *arguments]
                workers.start(name, arguments)
            ready = workers.events(dict.fromkeys(names, "READY"))
            affinity = dict(requested=cpus, observed=None)
            if hasattr(os, "sched_getaffinity"):
                affinity["observed"] = {name: sorted(os.sched_getaffinity(ready[name]["pid"])) for name in names}
                if cpus is not None:
                    require(affinity["observed"] == {name: [cpus[actor_number(name)]] for name in names},
                            "Observed worker affinity differs")
            write_json(output / "affinity.json", affinity)
            workers.send(names, "CLOCK 1")
            workers.events(dict.fromkeys(names, "CLOCK"))
            storage = {"initial": session_storage(session, setup, output, "initial")}
            workers.send(names, "PRELOAD")
            workers.events(dict.fromkeys(names, "PRELOADED"))
            storage["preloaded"] = session_storage(session, setup, output, "preloaded")
            workers.send(names, "READY")
            workers.events(dict.fromkeys(names, "WARM"))
            storage["warmed"] = session_storage(session, setup, output, "warmed")
            t0 = ipc.clock_ns() + lead_ms * 1_000_000
            # Measure the coordinator's contribution during the same cohort.
            cpu_started = time.process_time_ns()
            workers.send(names, "START " + str(t0))
            workers.events(dict.fromkeys(names, "DONE"))
            coordinator_cpu_ns = time.process_time_ns() - cpu_started
            workers.record(dict(kind="coordinator_resources", cpu_ns=coordinator_cpu_ns, observed_ns=ipc.clock_ns()))
            storage["done"] = session_storage(session, setup, output, "done")
            write_json(output / "storage.json", storage)
            if request["profile"] in PARTIAL_PROFILES:
                workers.send(names, "DRAIN")
                workers.events(dict.fromkeys(names, "DRAINED"))
            workers.send(names, "FINISH")
            workers.exited()
    finally:
        workers.close()


def authenticate(directory, request, case, version, cpus):
    partial = request["profile"] in PARTIAL_PROFILES
    control = [load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    starts = {item["worker"]: item for item in control if item["kind"] == "start"}
    names = worker_names(case)
    require(len({item["pid"] for item in starts.values()}) == len(names) + 1 and set(starts) == {"setup", *names},
            "Each endpoint and setup must be a separate process")
    require(all(item["kind"] == "coordinator_resources" or item.get("worker") in starts for item in control),
            "Unexpected benchmark actor in the control evidence")
    setup = load_json((directory / "setup.stdout.txt").read_text())
    require(setup["event"] == "SETUP" and setup["pid"] == starts["setup"]["pid"] and setup["version"] == version,
            "Setup transcript is inconsistent")
    prepared = load_json((directory / "setup.command.json").read_text())
    require(prepared == starts["setup"]["argv"], "Setup argv changed")
    binary = Path(prepared[0])
    session = Path(prepared[prepared.index("--directory") + 1])
    require(prepared == command(binary, "setup", request["profile"], case, session), "Unexpected setup command")
    affinity = load_json((directory / "affinity.json").read_text())
    require(affinity["requested"] == cpus, "Attempt CPU setting differs from the frozen study")
    resources = [item for item in control if item["kind"] == "coordinator_resources"]
    require(len(resources) == 1 and type(resources[0]["cpu_ns"]) is int and resources[0]["cpu_ns"] >= 0,
            "Missing coordinator CPU evidence")
    timing = {}
    for name in names:
        actor = actor_number(name)
        role = "consumer" if actor else "producer"
        original = load_json((directory / (name + ".command.json")).read_text())
        require(original == starts[name]["argv"], "Worker argv changed")
        out = Path(original[original.index("--output") + 1])
        invocation = command(binary, role, request["profile"], case, session, out, actor)
        if cpus is not None:
            invocation = ["taskset", "--cpu-list", str(cpus[actor]), *invocation]
            require(affinity["observed"][name] == [cpus[actor]], "Worker affinity differs")
        require(original == invocation and out.name == name + ".bin", "Unexpected worker command")
        recorded = [load_json(line) for line in (directory / (name + ".stdout.txt")).read_text().splitlines()]
        observed = [item for item in control if item["kind"] == "event" and item["worker"] == name]
        expected_events = ["READY", "CLOCK", "PRELOADED", "WARM", "DONE"]
        if partial:
            expected_events.append("DRAINED")
        require(recorded == [item["value"] for item in observed] and
                [item["event"] for item in recorded] == expected_events,
                "Worker control transcript is incomplete or differs")
        require(all(item["role"] == role and item["actor"] == actor and item["version"] == version and
                    item["pid"] == starts[name]["pid"] for item in recorded), "Worker identity/version differs")
        ready, clock, _, _, done = recorded[:5]
        cmds = [item for item in control if item["kind"] == "command" and item["worker"] == name]
        expected_commands = ["CLOCK", "PRELOAD", "READY", "START"] + (["DRAIN"] if partial else []) + ["FINISH"]
        require([item["value"].split()[0] for item in cmds] == expected_commands,
                "Unexpected benchmark barrier commands")
        require(ready["clock"] == "CLOCK_MONOTONIC" and ready["clock_resolution_ns"] > 0 and
                clock["nonce"] == 1 and cmds[0]["value"] == "CLOCK 1" and
                cmds[0]["sent_ns"] <= clock["clock_ns"] <= observed[1]["observed_ns"],
                "Monotonic clock appears to have a different epoch in a worker")
        t0 = int(cmds[3]["value"].split()[1])
        withheld = partial and 0 < actor <= case["held_destinations"]
        require(cmds[3]["sent_ns"] <= done["start_received_ns"] and
                cmds[3]["sent_ns"] < t0 == done["t0_ns"] <= done["active_start_ns"] <= done["end_ns"] <= observed[4]["observed_ns"] and
                (withheld or done["active_start_ns"] < done["end_ns"]),
                "Measured barrier timestamps are invalid")
        pause_begin, pause_end = done["pause_begin_ns"], done["pause_end_ns"]
        if case["pause_at"] and actor == case["destinations"]:
            require(done["active_start_ns"] <= pause_begin < pause_end <= done["end_ns"] and
                    pause_end - pause_begin >= case["pause_ms"] * 1_000_000, "Requested consumer pause did not occur")
        else:
            require(pause_begin == pause_end == 0, "Unexpected consumer pause")
        buffers = ready.get("socket_buffers")
        if request["profile"] == "nanomsg":
            require(type(buffers) is list and len(buffers) == (1 if actor else case["destinations"]) and all(
                item["requested"] == 131072 and item["send"] > 0 and item["receive"] > 0 for item in buffers),
                "Nanomsg actor omitted socket topology or actual buffer sizes")
        else:
            require(buffers is None, "Native actor unexpectedly reported nanomsg buffers")
        timing[name] = dict(done, done_observed_ns=observed[4]["observed_ns"], start_dispatched_ns=cmds[3]["sent_ns"],
                            clock_read_mean_ns=ready["clock_read_mean_ns"], socket_buffers=buffers)
        if partial:
            drained = recorded[5]
            require(drained["priming_deliveries"] == int(withheld) and
                    observed[4]["observed_ns"] <= cmds[4]["sent_ns"] <= drained["drain_end_ns"] <=
                    observed[5]["observed_ns"] <= cmds[5]["sent_ns"], "Post-measurement drain has invalid timing")
            timing[name].update(drain_begin_ns=cmds[4]["sent_ns"], drain_end_ns=drained["drain_end_ns"],
                                priming_deliveries=drained["priming_deliveries"])
    require(len({item["t0_ns"] for item in timing.values()}) == 1, "Actors did not share the measured T0")
    for name in starts:
        require(any(item["kind"] == "exit" and item["worker"] == name and item["returncode"] == 0 for item in control),
                "Missing successful exit for " + name)
    return setup, timing, resources[0]["cpu_ns"]


def raw_rows(path):
    content = path.read_bytes()
    require(len(content) >= 16 and content[:8] == b"ANGPUB63", "Missing or invalid Publishing raw sidecar")
    count, = struct.unpack_from("<Q", content, 8)
    require(len(content) == 16 + count * ROW.size, "Publishing raw sidecar count/size differs")
    return ROW.iter_unpack(memoryview(content)[16:])


def expected_hash(size, row):
    # Independent reference envelope and body used to anchor the cross-actor
    # hashes at phase boundaries. Each worker verifies every received byte.
    raw = struct.pack("<HHI3Q", 1, 1, 0, row[SEQUENCE], row[SCHEDULED], row[LOGICAL])
    raw += bytes((row[SEQUENCE] + index) & 255 for index in range(32, size))
    digest = 14695981039346656037
    for byte in raw:
        digest = ((digest ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return digest


def quantiles(values):
    ordered = sorted(values)
    require(ordered and ordered[0] >= 0, "Invalid or empty latency population")
    count = len(ordered)
    result = dict(samples=count, p50_ns=ordered[math.ceil(0.50 * count) - 1],
                  min_ns=ordered[0], max_ns=ordered[-1])
    if count >= 10000:
        rank = math.ceil(0.99 * count)
        result.update(p99_ns=ordered[rank - 1], p99_rank=rank, p99_samples_at_or_above_rank=count - rank + 1)
    return result


def rate(count, end, start):
    require(end > start, "Completion interval is empty")
    return count * 1_000_000_000 / (end - start)


def validate_attempt(directory, request, case, version, cpus):
    if request["profile"] in PARTIAL_PROFILES:
        return validate_partial_attempt(directory, request, case, version, cpus)
    setup, timing, coordinator_cpu = authenticate(directory, request, case, version, cpus)
    storage = load_json((directory / "storage.json").read_text())
    native = request["profile"] != "nanomsg"
    required = request["profile"] == "native-required"
    count = case["destinations"]
    retained = case["history"] + case["warmup"]
    total = retained + case["messages"]
    t0 = timing["producer"]["t0_ns"]
    names = worker_names(case)
    producer = []
    edges = [[] for _ in range(count)]
    for row in raw_rows(directory / "producer.bin"):
        seq, _, logical = row[:3]
        require(seq == len(producer) + 1 and 0 < row[SCHEDULED] <= logical <= row[CALL_BEGIN] <= row[CALL_END] and
                row[SCHEDULED] == (logical if seq <= retained else t0) and
                row[CALL_END] == row[COMPLETE] and row[ACK] == 0 and row[QUEUE_SEQUENCE] == 0 and
                row[SUCCESS_NS] <= row[API_NS] <= row[CALL_END] - row[CALL_BEGIN], "Invalid producer observation")
        destination = row[DESTINATION]
        if native:
            require(destination == 0 and row[PUBLICATION] == seq and row[INCARNATION] > 0 and
                    logical <= row[ID_BEGIN] <= row[ID_END] <= row[CALL_BEGIN], "Native publication issuance differs")
        else:
            require(row[PUBLICATION] == row[INCARNATION] == row[ID_BEGIN] == row[ID_END] == 0,
                    "Nanomsg reported native identity")
        if destination:
            require(not native and 1 <= destination <= count and len(edges[destination - 1]) + 1 == seq,
                    "Nanomsg socket order or identity differs")
            edges[destination - 1].append(row)
        else:
            producer.append(row)
            if seq in {1, case["history"], case["history"] + 1, retained, retained + 1, total}:
                require(expected_hash(case["payload_bytes"], row) == row[HASH], "Reference payload differs")
            if not native:
                previous_end = row[CALL_BEGIN]
                for series in edges:
                    require(len(series) == seq, "A nanomsg logical publication missed an edge")
                    edge = series[-1]
                    require(edge[:3] == row[:3] and edge[HASH] == row[HASH] and
                            previous_end <= edge[CALL_BEGIN] <= edge[CALL_END] <= row[CALL_END],
                            "Nanomsg copies differ or do not follow the fixed destination order")
                    previous_end = edge[CALL_END]
                require(previous_end == row[CALL_END], "Nanomsg acceptance boundary differs")
    require(len(producer) == total and (native or all(len(series) == total for series in edges)),
            "Incomplete accepted publication population")
    measured = producer[retained:]
    require(timing["producer"]["active_start_ns"] <= measured[0][LOGICAL] <= measured[-1][CALL_END] <=
            timing["producer"]["end_ns"], "Producer samples outside the timed cohort")
    last_received = [0] * case["messages"]
    last_verified = [0] * case["messages"]
    last_ack = [0] * case["messages"]
    per_dest = {}
    for actor, name in enumerate(names[1:], 1):
        delivery = []
        verification = []
        ack_costs = []
        last_row = None
        for seq, row in enumerate(raw_rows(directory / (name + ".bin")), 1):
            require(seq <= total, "Unexpected extra consumer delivery")
            sent = producer[seq - 1]
            require(row[DESTINATION] == actor and row[:3] == sent[:3] and row[HASH] == sent[HASH] and
                    row[CALL_BEGIN] <= row[CALL_END] and row[LOGICAL] <= row[CALL_END] <= row[COMPLETE] and
                    row[SUCCESS_NS] <= row[API_NS] <= row[CALL_END] - row[CALL_BEGIN],
                    "Missing, duplicate, reordered, late or mismatching consumer observation")
            require(row[PUBLICATION] == sent[PUBLICATION] and row[INCARNATION] == sent[INCARNATION] and
                    row[QUEUE_SEQUENCE] == (seq if native else 0), "Wrong immutable publication or Queue sequence")
            require(row[ACK] >= row[COMPLETE] if required else row[ACK] == 0, "Consumer acknowledgment mode differs")
            if seq > retained:
                index = seq - retained - 1
                require(timing[name]["active_start_ns"] <= row[CALL_BEGIN] <= (row[ACK] or row[COMPLETE]) <= timing[name]["end_ns"],
                        "Consumer sample outside the timed cohort")
                if actor == count and index + 1 == case["pause_at"]:
                    require(timing[name]["pause_end_ns"] <= row[CALL_BEGIN], "Paused consumer received too early")
                delivery.append(row[CALL_END] - row[LOGICAL])
                verification.append(row[COMPLETE] - row[CALL_END])
                if required:
                    ack_costs.append(row[ACK] - row[COMPLETE])
                last_received[index] = max(last_received[index], row[CALL_END])
                last_verified[index] = max(last_verified[index], row[COMPLETE])
                last_ack[index] = max(last_ack[index], row[ACK])
            last_row = row
        require(last_row is not None and last_row[SEQUENCE] == total and len(delivery) == case["messages"],
                "Incomplete verified consumer population")
        actor_summary = dict(verified_deliveries=len(delivery), delivery=quantiles(delivery), verification=quantiles(verification),
                             verified_per_second=rate(len(delivery), last_row[COMPLETE], t0))
        if required:
            actor_summary.update(acknowledged_deliveries=len(ack_costs), ack=quantiles(ack_costs))
        if not native:
            edge_samples = edges[actor - 1][retained:]
            actor_summary["accepted_send_call_api"] = quantiles([row[SUCCESS_NS] for row in edge_samples])
            actor_summary["send_call_api_including_retries"] = quantiles([row[API_NS] for row in edge_samples])
        per_dest[name] = actor_summary
    initial = 4096 if native else 0
    record_bytes = setup["bytes_per_record"]
    require((native and initial < setup["reserved_producer_bytes"] and record_bytes >= case["payload_bytes"]) or
            (not native and setup["reserved_producer_bytes"] == record_bytes == 0), "Incorrect storage bounds")
    for key, bound in (("initial", 0), ("preloaded", case["history"]), ("warmed", retained), ("done", total)):
        require(storage[key]["producer_committed_bytes"] == initial + record_bytes * bound,
                "Committed producer byte growth differs from the exact drained/accepted population")
        tail = directory / (key + ".tail.bin")
        if native:
            require(struct.unpack("<Q", tail.read_bytes())[0] == storage[key]["producer_committed_bytes"],
                    "Stored committed byte count differs from the observed native tail")
        else:
            require(not tail.exists(), "Nanomsg unexpectedly retained a producer log")
    logical_to_last = quantiles([end - row[LOGICAL] for end, row in zip(last_received, measured)])
    final_count = len(last_verified)
    report = dict(request=request, accepted_logical=final_count, verified_logical=final_count,
                  verified_deliveries=final_count * count, per_destination=per_dest,
                  first_send_ns=measured[0][LOGICAL], t0_ns=t0, last_verified_ns=max(last_verified),
                  verified_logical_per_second=rate(final_count, max(last_verified), t0),
                  verified_from_first_send_per_second=rate(final_count, max(last_verified), measured[0][LOGICAL]),
                  verified_deliveries_per_second=rate(final_count * count, max(last_verified), t0),
                  delivery_to_last=logical_to_last,
                  producer_complete_path=quantiles([row[CALL_END] - row[LOGICAL] for row in measured]),
                  producer_successful_api=quantiles([row[SUCCESS_NS] for row in measured]),
                  producer_api_including_retries=quantiles([row[API_NS] for row in measured]),
                  producer_retries=sum(row[RETRIES] for row in measured),
                  producer_retried_logical=sum(row[RETRIES] > 0 for row in measured),
                  producer_reserved_bytes=setup["reserved_producer_bytes"], storage=storage,
                  coordinator_cpu_ns=coordinator_cpu, participant_resources=timing,
                  participant_cpu_ns=sum(actor["user_ns"] + actor["system_ns"] for actor in timing.values()))
    if native:
        report["producer_issue"] = quantiles([row[ID_END] - row[ID_BEGIN] for row in measured])
    if required:
        report.update(acknowledged_logical=final_count, acknowledged_deliveries=final_count * count,
                      acknowledged_logical_per_second=rate(final_count, max(last_ack), t0),
                      ack_to_last=quantiles([end - row[LOGICAL] for end, row in zip(last_ack, measured)]))
    return report


def validate_partial_attempt(directory, request, case, version, cpus):
    setup, timing, coordinator_cpu = authenticate(directory, request, case, version, cpus)
    storage = load_json((directory / "storage.json").read_text())
    required = request["profile"] == "partial-required"
    count = case["destinations"]
    held = case["held_destinations"]
    total = case["messages"] + 1
    t0 = timing["producer"]["t0_ns"]
    complete_mask = (1 << count) - 1
    expected_mask = complete_mask ^ ((1 << held) - 1)
    producer = list(raw_rows(directory / "producer.bin"))
    require(len(producer) == total, "Missing or duplicate producer operation")
    for seq, row in enumerate(producer, 1):
        require(row[SEQUENCE] == row[PUBLICATION] == seq and row[INCARNATION] > 0 and
                row[SCHEDULED] == (row[LOGICAL] if seq == 1 else t0) and row[SCHEDULED] <= row[LOGICAL] <=
                row[ID_BEGIN] <= row[ID_END] <= row[CALL_BEGIN] <= row[CALL_END] == row[COMPLETE] and
                row[ACK] == row[QUEUE_SEQUENCE] == row[RETRIES] == 0 and
                row[SUCCESS_NS] == row[API_NS] <= row[CALL_END] - row[CALL_BEGIN] and
                row[DESTINATION] == (complete_mask if seq == 1 else expected_mask),
                "Producer ID, transport call, or accepted route mask differs")
        if seq in (1, 2, total):
            require(row[HASH] == expected_hash(case["payload_bytes"], row), "Reference payload differs")
    measured = producer[1:]
    sender = timing["producer"]
    require(sender["active_start_ns"] <= measured[0][LOGICAL] <= measured[-1][CALL_END] <= sender["end_ns"],
            "Producer samples outside the timed cohort")

    last_received = [0] * case["messages"]
    last_verified = [0] * case["messages"]
    last_ack = [0] * case["messages"]
    per_dest = {}
    for actor, name in enumerate(worker_names(case)[1:], 1):
        consumer = list(raw_rows(directory / (name + ".bin")))
        route_bit = 1 << (actor - 1)
        expected = [sent for sent in producer if sent[DESTINATION] & route_bit]
        require(len(expected) == len(consumer), "Delivery count differs from the accepted route population")
        delivery = []
        for local_seq, (row, sent) in enumerate(zip(consumer, expected), 1):
            require(row[DESTINATION] == actor and row[:3] == sent[:3] and row[HASH] == sent[HASH] and
                    row[PUBLICATION] == sent[PUBLICATION] and row[INCARNATION] == sent[INCARNATION] and
                    row[QUEUE_SEQUENCE] == local_seq and row[CALL_BEGIN] <= row[CALL_END] and
                    row[LOGICAL] <= row[CALL_END] <= row[COMPLETE] and
                    row[SUCCESS_NS] <= row[API_NS] <= row[CALL_END] - row[CALL_BEGIN] and
                    (row[ACK] >= row[COMPLETE] if required else row[ACK] == 0),
                    "Destination delivered a wrong, extra or unacknowledged publication")
            endpoint_end = row[ACK] or row[COMPLETE]
            if sent[SEQUENCE] == 1:
                phase = timing[name]
                require((phase["drain_begin_ns"] <= row[CALL_BEGIN] <= endpoint_end <= phase["drain_end_ns"])
                        if actor <= held else endpoint_end <= t0,
                        "The priming publication escaped its intended phase")
                continue
            index = sent[SEQUENCE] - 2
            require(timing[name]["active_start_ns"] <= row[CALL_BEGIN] <= endpoint_end <= timing[name]["end_ns"],
                    "Delivery sample outside the timed cohort")
            delivery.append(row[CALL_END] - row[LOGICAL])
            last_received[index] = max(last_received[index], row[CALL_END])
            last_verified[index] = max(last_verified[index], row[COMPLETE])
            last_ack[index] = max(last_ack[index], row[ACK])
        per_dest[name] = dict(accepted=len(expected) - 1, rejected=total - len(expected),
                              delivered=len(delivery), acknowledged=len(delivery) if required else 0, skipped=0,
                              policy="allow_loss" if case["allow_loss"] and actor == count else "recover_from_log")
        if delivery:
            per_dest[name]["delivery"] = quantiles(delivery)

    fully_accepted = sum(row[DESTINATION] == complete_mask for row in measured)
    fully_rejected = sum(row[DESTINATION] == 0 for row in measured)
    accepted = len(measured) - fully_rejected
    record_bytes = setup["bytes_per_record"]
    for key, records in (("initial", 0), ("preloaded", 0), ("warmed", 1), ("done", 1 + accepted)):
        committed = 4096 + record_bytes * records
        require(4096 < setup["reserved_producer_bytes"] and record_bytes >= case["payload_bytes"] and
                storage[key]["producer_committed_bytes"] == committed ==
                struct.unpack("<Q", (directory / (key + ".tail.bin")).read_bytes())[0],
                "A rejected-only operation used producer-log capacity or a retained operation missed a record")
    counts = {key + "_routes": sum(route[key] for route in per_dest.values())
              for key in ("accepted", "rejected", "delivered", "acknowledged", "skipped")}
    report = dict(request=request, attempted_logical=len(measured), fully_accepted_logical=fully_accepted,
                  partially_accepted_logical=accepted - fully_accepted, fully_rejected_logical=fully_rejected,
                  verified_logical=sum(bool(end) for end in last_verified), per_destination=per_dest, **counts,
                  logical_attempts_per_second=rate(len(measured), measured[-1][CALL_END], t0),
                  producer_publish_api=quantiles([row[API_NS] for row in measured]),
                  storage=storage, producer_reserved_bytes=setup["reserved_producer_bytes"],
                  coordinator_cpu_ns=coordinator_cpu, participant_resources=timing,
                  participant_cpu_ns=sum(actor["user_ns"] + actor["system_ns"] for actor in timing.values()))
    require(report["verified_logical"] == accepted and report["accepted_routes"] == report["delivered_routes"],
            "Logical completion did not cover every accepted route")
    if accepted:
        report.update(verified_logical_per_second=rate(accepted, max(last_verified), t0),
                      delivery_to_last=quantiles([end - row[LOGICAL] for end, row in zip(last_received, measured) if end]))
        if required:
            report.update(acknowledged_logical_per_second=rate(accepted, max(last_ack), t0),
                          ack_to_last=quantiles([end - row[LOGICAL] for end, row in zip(last_ack, measured) if end]))
    return report


def frozen_source(commit, root=ROOT):
    snapshot = provenance.source_snapshot(commit, root=root)
    for name in SCRIPT_INPUTS:
        original = subprocess.check_output(["git", "show", commit + ":" + name], cwd=root)
        require((root / name).read_bytes() == original, "Benchmark helper is outside frozen source: " + name)
        snapshot["sha256"][name] = sha256(root / name)
    snapshot["version"] = (root / "VERSION").read_text().strip()
    return snapshot


def archive_attempt(directory, output, number):
    target = output / "raw" / f"attempt-{number:04d}.tar.gz"
    with tarfile.open(target, "x:gz", compresslevel=1) as archive:
        for path in sorted(directory.iterdir()):
            require(path.is_file() and not path.is_symlink(), "Invalid raw evidence member")
            archive.add(path, arcname=path.name, recursive=False)
    return str(target.relative_to(output)), sha256(target)


def spread(values):
    return dict(median=statistics.median(values), min=min(values), max=max(values))


def summary(reports):
    if "revision" in reports[0]["request"]:
        return paired_summary(reports)
    if reports[0]["request"]["profile"] in PARTIAL_PROFILES:
        return partial_summary(reports)
    cells = {}
    for report in reports:
        request = report["request"]
        cells.setdefault(request["case"], {}).setdefault(request["profile"], []).append(report)
    result = {}
    for case, profiles in cells.items():
        result[case] = {}
        for profile, runs in profiles.items():
            latency = [run["delivery_to_last"] for run in runs]
            row = dict(runs=len(runs), verified_per_run=runs[0]["verified_logical"],
                       verified_logical_per_second=spread([run["verified_logical_per_second"] for run in runs]),
                       delivery_to_last_p50_ns=spread([item["p50_ns"] for item in latency]),
                       producer_successful_api_p50_ns=spread([run["producer_successful_api"]["p50_ns"] for run in runs]),
                       producer_retries=spread([run["producer_retries"] for run in runs]),
                       participant_cpu_ns=spread([run["participant_cpu_ns"] for run in runs]),
                       reserved_producer_bytes=runs[0]["producer_reserved_bytes"],
                       measured_growth_bytes=runs[0]["storage"]["done"]["producer_committed_bytes"] -
                                             runs[0]["storage"]["warmed"]["producer_committed_bytes"])
            if "p99_ns" in latency[0]:
                row["delivery_to_last_p99_ns"] = spread([item["p99_ns"] for item in latency])
            row["per_destination"] = {name: {"delivery_p50_ns": spread([
                run["per_destination"][name]["delivery"]["p50_ns"] for run in runs])}
                                      for name in runs[0]["per_destination"]}
            if "p99_ns" in latency[0]:
                for name in row["per_destination"]:
                    row["per_destination"][name]["delivery_p99_ns"] = spread([
                        run["per_destination"][name]["delivery"]["p99_ns"] for run in runs])
            if profile == "native-required":
                row["acknowledged_logical_per_second"] = spread([run["acknowledged_logical_per_second"] for run in runs])
                if "p99_ns" in latency[0]:
                    row["ack_to_last_p99_ns"] = spread([run["ack_to_last"]["p99_ns"] for run in runs])
            result[case][profile] = row
    return result


def latency_summary(row, runs, key):
    values = [report[key] for report in runs]
    for suffix in ("p50_ns", "p99_ns"):
        if suffix in values[0]:
            row[key + "_" + suffix] = spread([item[suffix] for item in values])


def partial_summary(reports):
    cells = {}
    for report in reports:
        request = report["request"]
        cells.setdefault(request["case"], {}).setdefault(request["profile"], []).append(report)
    result = {}
    for case, profiles in cells.items():
        result[case] = {}
        for profile, runs in profiles.items():
            row = dict(runs=len(runs))
            for key in ("attempted_logical", "fully_accepted_logical", "partially_accepted_logical",
                        "fully_rejected_logical", "verified_logical", "accepted_routes", "rejected_routes",
                        "delivered_routes", "acknowledged_routes", "skipped_routes"):
                require(all(run[key] == runs[0][key] for run in runs), "Partial population changed across rounds")
                row[key] = runs[0][key]
            row["measured_growth_bytes"] = (runs[0]["storage"]["done"]["producer_committed_bytes"] -
                                            runs[0]["storage"]["warmed"]["producer_committed_bytes"])
            for key in ("logical_attempts_per_second", "verified_logical_per_second",
                        "acknowledged_logical_per_second", "participant_cpu_ns"):
                if key in runs[0]:
                    row[key] = spread([run[key] for run in runs])
            for key in ("producer_publish_api", "delivery_to_last", "ack_to_last"):
                if key in runs[0]:
                    latency_summary(row, runs, key)
            row["per_destination"] = {}
            for name in runs[0]["per_destination"]:
                routes = [run["per_destination"][name] for run in runs]
                destination = {key: value for key, value in routes[0].items() if key != "delivery"}
                if "delivery" in routes[0]:
                    latency_summary(destination, routes, "delivery")
                row["per_destination"][name] = destination
            result[case][profile] = row
    return result


def paired_summary(reports):
    revisions = ("baseline", "candidate")
    runs = {name: [] for name in revisions}
    cells = {}
    for report in reports:
        request = report["request"]
        runs[request["revision"]].append(dict(report, request={key: value for key, value in request.items() if key != "revision"}))
        cell = cells.setdefault(request["case"], {}).setdefault(request["profile"], {})
        cell.setdefault(request["round"], {})[request["revision"]] = report
    comparisons = {}
    for case, profiles in cells.items():
        comparisons[case] = {}
        for profile, paired in profiles.items():
            values = {"verified_logical_per_second": [], "delivery_to_last_p99_ns": [],
                      "ack_to_last_p99_ns": []}
            for pair in paired.values():
                baseline, candidate = (pair[name] for name in revisions)
                values["verified_logical_per_second"].append(
                    100 * (candidate["verified_logical_per_second"] / baseline["verified_logical_per_second"] - 1))
                for key in ("delivery_to_last", "ack_to_last"):
                    if "p99_ns" in baseline.get(key, {}) and baseline[key]["p99_ns"] > 0:
                        values[key + "_p99_ns"].append(100 * (candidate[key]["p99_ns"] / baseline[key]["p99_ns"] - 1))
            comparisons[case][profile] = dict(pairs=len(paired), paired_change_percent={
                key: spread(samples) for key, samples in values.items() if samples})
    return dict(baseline=summary(runs["baseline"]), candidate=summary(runs["candidate"]), paired=comparisons)


def benchmark_build_snapshot(binary, output):
    _, build = provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        path = binary.parent / "CMakeFiles" / "angaria_publishing_comparison.dir" / name
        if path.is_file():
            retained = output / "provenance" / ("angaria_publishing_comparison-" + name)
            shutil.copyfile(path, retained)
            build["sha256"][retained.name] = sha256(retained)
    return build


def collect(options):
    output = options.output.resolve()
    binary = options.binary.resolve(strict=True)
    cpus = options.cpus
    paired = options.baseline_binary is not None
    require(paired == bool(options.baseline_commit), "Provide both baseline executable and commit")
    if options.partial:
        require(not paired, "Partial measurement requires one revision")
        plan_options = dict(partial=True, messages=12288 if options.messages is None else options.messages,
                            budget_ms=options.budget_ms)
    else:
        plan_options = dict(destinations=options.destinations, payloads=options.payloads, history=options.history,
                            warmup=options.warmup, messages=16384 if options.messages is None else options.messages,
                            pressure=options.pressure, budget_ms=options.budget_ms)
        if paired:
            plan_options["paired"] = True
    cases, attempts = plan(**plan_options)
    max_actors = 1 + max(case["destinations"] for case in cases.values())
    require(cpus is None or (hasattr(os, "sched_getaffinity") and len(cpus) == max_actors and
                            len(cpus) == len(set(cpus)) and set(cpus) <= os.sched_getaffinity(0)),
            "Specify one available Linux CPU for the producer and each destination")
    require(options.timeout > 3 * (options.budget_ms / 1000) and 1 <= options.start_lead_ms <= 1000,
            "Coordinator must cover three worker phases and use a bounded start lead")
    snapshot = frozen_source(options.source_commit)
    binaries = {"candidate": binary}
    snapshots = {"candidate": snapshot}
    if paired:
        baseline = options.baseline_binary.resolve(strict=True)
        baseline_cache = provenance.cache_values(baseline.parent / "CMakeCache.txt")
        baseline_root = Path(baseline_cache["CMAKE_HOME_DIRECTORY"])
        snapshots["baseline"] = frozen_source(options.baseline_commit, root=baseline_root)
        require(snapshots["baseline"]["commit"] != snapshot["commit"], "Revision control requires different commits")
        binaries["baseline"] = baseline
    output.mkdir(parents=True, exist_ok=False)
    (output / "raw").mkdir()
    build = benchmark_build_snapshot(binary, output)
    manifest = dict(format="angaria-publishing-study-v1", host_label=options.host_label, source=snapshot, build=build,
                    dependency=ipc.pinned_dependency(), started_utc=datetime.now(timezone.utc).isoformat(),
                    plan_options=plan_options, cases=cases, attempts=attempts, cpus=cpus,
                    time_budget_seconds=options.timeout, start_lead_ms=options.start_lead_ms,
                    commands=sys.argv, raw_sha256={}, failures=[], complete=False)
    if paired:
        baseline_output = output / "baseline"
        baseline_output.mkdir()
        manifest["baseline"] = dict(source=snapshots["baseline"], build=benchmark_build_snapshot(baseline, baseline_output))
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in attempts:
        failure = None
        with tempfile.TemporaryDirectory(prefix="angaria-pub-attempt-", dir=output) as temporary:
            directory = Path(temporary)
            try:
                case = cases[request["case"]]
                require(shutil.disk_usage("/tmp").free >= 256 * 1024 * 1024, "Less than 256 MiB free in /tmp")
                revision = request.get("revision", "candidate")
                execute(binaries[revision], request, case, directory, options.timeout, options.start_lead_ms, cpus)
                report = validate_attempt(directory, request, case, snapshots[revision]["version"], cpus)
                reports.append(report)
                write_json(directory / "report.json", report)
            except BaseException as error:
                failure = dict(attempt=request["attempt"], type=type(error).__name__, error=str(error))
                manifest["failures"].append(failure)
                write_json(directory / "failure.json", failure)
            finally:
                path, digest = archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][path] = digest
                write_json(output / "manifest.json", manifest)
        print(json.dumps(dict(request=request, failure=failure), sort_keys=True), flush=True)
        if failure is not None:
            break
    manifest.update(source_after=frozen_source(options.source_commit), executable_sha256_after=sha256(binary),
                    completed_utc=datetime.now(timezone.utc).isoformat(),
                    complete=not manifest["failures"] and len(reports) == len(attempts))
    if paired:
        manifest["baseline"].update(source_after=frozen_source(options.baseline_commit, root=baseline_root),
                                    executable_sha256_after=sha256(baseline))
    write_json(output / "manifest.json", manifest)
    require(manifest["complete"], "Study incomplete; all attempted evidence was retained")
    write_json(output / "summary.json", summary(reports))


def verify_build(entry, output):
    require(entry["source"] == entry["source_after"] and
            entry["executable_sha256_after"] == entry["build"]["sha256"]["executable"],
            "Source or executable provenance changed")
    for name, digest in entry["build"]["sha256"].items():
        if name not in ("angaria.a", "nanomsg.a", "executable"):
            require(name == Path(name).name and sha256(output / "provenance" / name) == digest, "Build evidence changed")


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["format"] == "angaria-publishing-study-v1" and manifest["complete"] and not manifest["failures"],
            "Incomplete or failed collection")
    require(manifest["dependency"] == ipc.pinned_dependency(), "Dependency provenance changed")
    verify_build(manifest, output)
    versions = {"candidate": manifest["source"]["version"]}
    if "baseline" in manifest:
        verify_build(manifest["baseline"], output / "baseline")
        versions["baseline"] = manifest["baseline"]["source"]["version"]
    cases, attempts = plan(**manifest["plan_options"])
    require(cases == manifest["cases"] and attempts == manifest["attempts"] and len(attempts) == len(manifest["raw_sha256"]),
            "Recorded plan or attempt population differs")
    reports = []
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(sha256(output / name) == manifest["raw_sha256"][name], "Raw archive checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-pub-verify-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(output / name, directory)
            version = versions[request.get("revision", "candidate")]
            report = validate_attempt(directory, request, cases[request["case"]], version, manifest["cpus"])
            require(report == load_json((directory / "report.json").read_text()), "Report differs from raw reconstruction")
            reports.append(report)
    require(summary(reports) == load_json((output / "summary.json").read_text()), "Summary differs from raw reconstruction")
    print(json.dumps(dict(verified_attempts=len(reports), source=manifest["source"]["commit"])))


def smoke(binary, output, profiles, partial=False):
    binary = binary.resolve(strict=True)
    output.mkdir(parents=True, exist_ok=False)
    if partial:
        cases, _ = plan_partial(64, 8000)
    else:
        cases = {"two-actors": dict(destinations=2, payload_bytes=64, history=8, warmup=8, messages=24, credits=1,
                                    pause_at=8, pause_ms=10, budget_ms=8000)}
    allowed_profiles = PARTIAL_PROFILES if partial else PROFILES
    require(profiles is None or set(profiles) <= set(allowed_profiles), "Invalid profile for the smoke cohort")
    for name, case in cases.items():
        for profile in profiles or allowed_profiles:
            directory = output / (name + "-" + profile if partial else profile)
            directory.mkdir()
            request = dict(attempt=1, case=name, profile=profile, round=1, position=1)
            execute(binary, request, case, directory, 30, 50, None)
            version = load_json((directory / "setup.stdout.txt").read_text())["version"]
            report = validate_attempt(directory, request, case, version, None)
            if not partial and profile != "nanomsg":
                require(report["producer_retries"] > 0, "One-credit pause failed to cause native backpressure")
            write_json(directory / "report.json", report)
            print(json.dumps(dict(case=name, profile=profile, verified=report["verified_logical"])))


def integers(text):
    return [int(part) for part in text.split(",")]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="command", required=True)
    collection = sub.add_parser("collect")
    collection.add_argument("binary", type=Path)
    collection.add_argument("--output", type=Path, required=True)
    collection.add_argument("--source-commit", required=True)
    collection.add_argument("--baseline-binary", type=Path)
    collection.add_argument("--baseline-commit")
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--cpus", type=integers)
    collection.add_argument("--destinations", type=integers, default=list(DESTINATIONS))
    collection.add_argument("--payloads", type=integers, default=list(PAYLOADS))
    collection.add_argument("--no-pressure", dest="pressure", action="store_false")
    collection.add_argument("--partial", action="store_true")
    for name, default in (("history", 8192), ("warmup", 4096), ("messages", None),
                          ("budget-ms", 30000), ("timeout", 125), ("start-lead-ms", 60)):
        collection.add_argument("--" + name, type=int, default=default)
    verification = sub.add_parser("verify")
    verification.add_argument("output", type=Path)
    smoke_test = sub.add_parser("smoke")
    smoke_test.add_argument("binary", type=Path)
    smoke_test.add_argument("output", type=Path)
    smoke_test.add_argument("--partial", action="store_true")
    smoke_test.add_argument("--profiles", choices=(*PROFILES, *PARTIAL_PROFILES), nargs="+")
    options = parser.parse_args()
    if options.command == "collect":
        collect(options)
    elif options.command == "verify":
        verify(options.output)
    else:
        smoke(options.binary, options.output, options.profiles, options.partial)


if __name__ == "__main__":
    main()
