#!/usr/bin/env python3
"""Collect and strictly reconstruct public multi-input Source/IPC comparisons.

Warmup is live traffic drained at a barrier. Every attempt, actor transcript and
binary row survives failures. Per-input quantiles are never pooled across runs;
current workloads compare policies and transport contracts, not equal semantics.
"""
import argparse
import csv
from datetime import datetime, timezone
import io
import json
import math
import os
from pathlib import Path
import selectors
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

ROOT = Path(__file__).resolve().parents[1]
PROFILES = ("rr-none", "rr-required", "strict-none", "strict-required", "nanomsg")
FAIR_PROFILES = ("fair-none", "fair-required")
WEIGHTED_PROFILES = ("weighted-none", "weighted-required")
LAYOUTS = ("distinct", "shared")
MAGIC = b"ANGASRC1"
PACKET_MAGIC = 0x414E475351534D31
ROW = struct.Struct("<12Q")
SCRIPT_INPUTS = ("benchmarks/source_selection_study.py", "benchmarks/producer_log_append_study.py",
                 "benchmarks/recorded_connection_study.py", "benchmarks/run_ipc_comparison.py", "benchmarks/run_native.py")
require, load_json, write_json, sha256 = common.require, common.load_json, common.write_json, common.sha256


def integer(value, label, minimum=0):
    require(type(value) is int and value >= minimum, "Invalid " + label)
    return value


def plan(inputs=(1, 2, 4, 8), layouts=LAYOUTS, rotations=3, messages=16384, warmup=4096, payload_bytes=64,
         ring_slots=8, budget_ms=60000, profiles=PROFILES, skew=1, random_seed=None):
    require(all(type(value) is int for value in inputs), "Noninteger input counts")
    for label, value in (("rotations", rotations), ("messages", messages), ("warmup", warmup),
                         ("payload_bytes", payload_bytes), ("ring_slots", ring_slots), ("budget_ms", budget_ms),
                         ("skew", skew)):
        integer(value, label)
    require(inputs and len(inputs) == len(set(inputs)) and set(inputs) <= {1, 2, 4, 8}, "Invalid input counts")
    require(layouts and len(layouts) == len(set(layouts)) and set(layouts) <= set(LAYOUTS), "Invalid layouts")
    require(profiles and len(profiles) == len(set(profiles)) and
            set(profiles) <= set(PROFILES + FAIR_PROFILES + WEIGHTED_PROFILES),
            "Invalid profiles")
    if random_seed is not None:
        require(integer(random_seed, "random seed") < 1 << 64, "Invalid random seed")
    require(random_seed is not None or not set(profiles).intersection(WEIGHTED_PROFILES),
            "WeightedRandom comparisons require an explicit seed")
    require(1 <= rotations <= 10 and 1 <= messages <= 262144 and 0 <= warmup <= 65536 and
            64 <= payload_bytes <= 4096 and payload_bytes % 8 == 0 and 1 <= ring_slots <= 65536 and
            1 <= budget_ms <= 600000 and 1 <= skew <= 255, "Invalid finite study bounds")
    cases, attempts = {}, []
    for layout in layouts:
        for count in inputs:
            name = f"{layout}-n{count}-p{payload_bytes}-k{ring_slots}"
            cases[name] = dict(inputs=count, layout=layout, messages=messages, warmup=warmup,
                               payload_bytes=payload_bytes, ring_slots=ring_slots, budget_ms=budget_ms)
            if skew != 1:
                cases[name]["skew"] = skew
            if random_seed is not None:
                cases[name]["random_seed"] = random_seed
    for case_index, name in enumerate(cases):
        for round_index in range(rotations):
            offset = (case_index + round_index) % len(profiles)
            order = profiles[offset:] + profiles[:offset]
            for position, profile in enumerate(order, 1):
                attempts.append(dict(attempt=len(attempts) + 1, case=name, profile=profile,
                                     round=round_index + 1, position=position))
    return cases, attempts


def measured_counts(case):
    primary = case["messages"]
    skew = case.get("skew", 1)
    return [primary] + [(primary + skew - 1) // skew] * (case["inputs"] - 1)


def command(binary, role, profile, case, session, output=None, actor=0):
    args = [str(binary), "--role", role, "--profile", profile, "--directory", str(session), "--actor", str(actor)]
    for name, value in case.items():
        args += ["--" + name.replace("_", "-"), str(value)]
    if output is not None:
        args += ["--output", str(output)]
    return args


def with_affinity(args, cpu):
    return args if cpu is None else ["taskset", "--cpu-list", str(cpu), *args]


def frozen_source(commit):
    result = provenance.source_snapshot(commit)
    for name in SCRIPT_INPUTS:
        original = subprocess.check_output(["git", "show", commit + ":" + name], cwd=ROOT)
        require((ROOT / name).read_bytes() == original, "Unfrozen Source study helper: " + name)
        result["sha256"][name] = sha256(ROOT / name)
    result["version"] = (ROOT / "VERSION").read_text().strip()
    return result


class Workers:
    """Bounded nonblocking control reads keep a stuck worker from hanging the coordinator."""
    def __init__(self, directory, timeout):
        self.directory, self.deadline = directory, time.monotonic() + timeout
        self.selector, self.workers = selectors.DefaultSelector(), {}
        self.control = (directory / "control.jsonl").open("w")

    def start(self, name, args):
        write_json(self.directory / (name + ".command.json"), args)
        stderr = (self.directory / (name + ".stderr.txt")).open("wb")
        stdout = (self.directory / (name + ".stdout.txt")).open("wb")
        try:
            process = subprocess.Popen(args, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=stderr)
        except BaseException:
            stderr.close()
            stdout.close()
            raise
        os.set_blocking(process.stdout.fileno(), False)
        self.workers[name] = dict(process=process, stderr=stderr, stdout=stdout, buffer=b"", bytes=0, pending=[])
        self.selector.register(process.stdout, selectors.EVENT_READ, name)
        self.record(dict(kind="start", worker=name, pid=process.pid, argv=args, observed_ns=ipc.clock_ns()))

    def record(self, value):
        self.control.write(json.dumps(value, sort_keys=True, allow_nan=False) + "\n")
        self.control.flush()

    def events(self, expected):
        result = {}
        while len(result) != len(expected):
            for name in expected:
                worker = self.workers[name]
                if name not in result and worker["pending"]:
                    event = worker["pending"].pop(0)
                    require(event.get("event") == expected[name], f"Unexpected {name} event: {event}")
                    require(event.get("pid") == worker["process"].pid, "Worker PID differs from executed process")
                    result[name] = event
            if len(result) == len(expected):
                break
            remaining = self.deadline - time.monotonic()
            require(remaining > 0, "Source comparison coordinator deadline exceeded")
            for key, _ in self.selector.select(min(0.1, remaining)):
                name = key.data
                worker = self.workers[name]
                block = os.read(key.fileobj.fileno(), 65536)
                if not block:
                    self.selector.unregister(key.fileobj)
                    require(name in result, name + " exited before required control event")
                    continue
                self.read_block(name, block)
        return result

    def read_block(self, name, block):
        worker = self.workers[name]
        worker["stdout"].write(block)
        worker["stdout"].flush()
        worker["bytes"] += len(block)
        require(worker["bytes"] <= 131072, "Worker exceeded bounded control output")
        worker["buffer"] += block
        while b"\n" in worker["buffer"]:
            line, worker["buffer"] = worker["buffer"].split(b"\n", 1)
            require(len(line) <= 32768, "Oversized control line")
            event = load_json(line.decode("utf-8"))
            require(type(event) is dict, "Control event must be an object")
            self.record(dict(kind="event", worker=name, observed_ns=ipc.clock_ns(), value=event))
            worker["pending"].append(event)
        require(len(worker["buffer"]) <= 32768, "Unterminated oversized control line")

    def send(self, names, message):
        for name in names:
            worker = self.workers[name]
            require(worker["process"].poll() is None, "Command sent to terminated worker")
            self.record(dict(kind="command", worker=name, sent_ns=ipc.clock_ns(), value=message))
            worker["process"].stdin.write((message + "\n").encode())
            worker["process"].stdin.flush()

    def exited(self):
        for name, worker in self.workers.items():
            remaining = self.deadline - time.monotonic()
            require(remaining > 0, "Deadline expired while reaping " + name)
            code = worker["process"].wait(timeout=remaining)
            self.record(dict(kind="exit", worker=name, returncode=code, observed_ns=ipc.clock_ns()))
            while True:
                block = os.read(worker["process"].stdout.fileno(), 65536)
                if not block:
                    break
                self.read_block(name, block)
            require(code == 0, name + " failed; original stderr retained")
            require(not worker["pending"] and not worker["buffer"], "Unexpected pending control output")

    def close(self):
        for name, worker in self.workers.items():
            process = worker["process"]
            if process.poll() is None:
                process.kill()
            try:
                code = process.wait(timeout=10)
                self.record(dict(kind="cleanup", worker=name, returncode=code))
            finally:
                for stream in (process.stdin, process.stdout, worker["stderr"], worker["stdout"]):
                    if stream is not None:
                        stream.close()
        self.selector.close()
        self.control.close()


def execute(binary, request, case, output, timeout, lead_ms, actor_cpus=None, *, session_root="/tmp"):
    # Live resources stay out of retained evidence. Raw samples, command lines,
    # original actor output and every control event are retained in output.
    workers = Workers(output, timeout)
    try:
        with tempfile.TemporaryDirectory(prefix="asrc-", dir=session_root) as temporary:
            session = Path(temporary) / "s"
            setup_args = command(binary, "setup", request["profile"], case, session)
            write_json(output / "setup.command.json", setup_args)
            setup = subprocess.Popen(setup_args, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            workers.record(dict(kind="start", worker="setup", pid=setup.pid, argv=setup_args, observed_ns=ipc.clock_ns()))
            try:
                stdout, stderr = setup.communicate(timeout=timeout)
            except BaseException:
                setup.kill()
                stdout, stderr = setup.communicate()
                (output / "setup.stdout.txt").write_bytes(stdout)
                (output / "setup.stderr.txt").write_bytes(stderr)
                raise
            (output / "setup.stdout.txt").write_bytes(stdout)
            (output / "setup.stderr.txt").write_bytes(stderr)
            workers.record(dict(kind="exit", worker="setup", returncode=setup.returncode, observed_ns=ipc.clock_ns()))
            require(setup.returncode == 0, "Source setup failed; original output retained")
            lines = stdout.decode().splitlines()
            require(len(lines) == 1, "Setup must emit one record")
            setup_event = load_json(lines[0])
            require(setup_event.get("event") == "SETUP", "Missing setup result")
            write_json(output / "setup.json", setup_event)
            cpus = actor_cpus or {}
            workers.start("consumer", with_affinity(command(binary, "consumer", request["profile"], case, session,
                                                             output / "consumer.samples.bin"), cpus.get("consumer")))
            ready = workers.events({"consumer": "READY"})
            producers = ["producer-" + str(index) for index in range(case["inputs"] if case["layout"] == "distinct" else 1)]
            for index, name in enumerate(producers):
                workers.start(name, with_affinity(command(binary, "producer", request["profile"], case, session,
                                                           output / (name + ".samples.bin"), index), cpus.get(name)))
            ready.update(workers.events({name: "READY" for name in producers}))
            names = ["consumer", *producers]
            if actor_cpus is not None:
                require(set(actor_cpus) == set(names), "Unexpected actor affinity request")
                observed = {name: sorted(os.sched_getaffinity(ready[name]["pid"])) for name in names}
                require(observed == {name: [cpu] for name, cpu in actor_cpus.items()}, "Actor CPU affinity differs")
                write_json(output / "affinity.json", observed)
            workers.send(names, "PRELOAD")
            warm = workers.events({name: "WARM" for name in names})
            t0 = ipc.clock_ns() + lead_ms * 1000000
            workers.send(names, "START " + str(t0))
            done = workers.events({name: "DONE" for name in names})
            # Keep every transport alive until consumer completion is observed.
            # In particular, NN_LINGER=0 may otherwise discard accepted tails.
            workers.send(names, "FINISH")
            workers.exited()
            write_json(output / "actors.json", dict(setup=setup_event, ready=ready, warm=warm, done=done, t0_ns=t0))
    finally:
        workers.close()


def read_samples(path):
    data = path.read_bytes()
    require(len(data) >= 16 and data[:8] == MAGIC, "Invalid raw Source sample header")
    count, = struct.unpack_from("<Q", data, 8)
    require(len(data) == 16 + count * ROW.size, "Truncated or trailing raw Source samples")
    return [row for row in ROW.iter_unpack(data[16:])]


def packet_hash(input_index, sequence, logical, size):
    data = struct.pack("<5Q", PACKET_MAGIC, input_index, sequence, logical, 1)
    data += bytes((input_index * 17 + sequence * 31 + offset) & 255 for offset in range(40, size))
    result = 14695981039346656037
    for byte in data:
        result = ((result ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return result


def quantiles(values):
    require(values and all(type(value) is int and value >= 0 for value in values), "Invalid latency population")
    ordered = sorted(values)
    result = dict(count=len(ordered), minimum_ns=ordered[0], maximum_ns=ordered[-1])
    for name, fraction in (("p50_ns", 0.5), ("p99_ns", 0.99)):
        result[name] = ordered[math.ceil(len(ordered) * fraction) - 1]
    if len(ordered) >= 100000:
        result["p999_ns"] = ordered[math.ceil(len(ordered) * 0.999) - 1]
    return result


def validate_transcripts(directory, actors, request, case, actor_cpus=None, expected_binary=None):
    """Authenticate reconstructed events against original stdout and coordinator control.

    This does not make the archive tamper proof; it prevents a derived JSON
    summary from silently replacing the original executed-role evidence.
    """
    names = ["consumer", *sorted(actors["ready"].keys() - {"consumer"})]
    controls = [load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    require(controls and all(type(row) is dict for row in controls), "Missing original control records")
    allowed = {"start", "event", "command", "exit", "cleanup"}
    require(all(row.get("kind") in allowed and row.get("worker") in {*names, "setup"} for row in controls),
            "Unknown original control record")
    setup_args = load_json((directory / "setup.command.json").read_text())
    require(type(setup_args) is list and len(setup_args) >= 2 and "--directory" in setup_args, "Invalid setup command")
    session = Path(setup_args[setup_args.index("--directory") + 1])
    binary = setup_args[0]
    require(expected_binary is None or binary == str(expected_binary), "Setup binary differs from frozen source build")
    if actor_cpus is not None:
        observed = load_json((directory / "affinity.json").read_text())
        require(set(actor_cpus) == set(names) and observed == {name: [cpu] for name, cpu in actor_cpus.items()},
                "Retained actor CPU affinity differs")
    starts, exits, event_positions, command_positions = {}, {}, {}, {}
    previous = 0
    for position, row in enumerate(controls):
        name, kind = row["worker"], row["kind"]
        if kind != "cleanup":
            stamp = integer(row.get("observed_ns", row.get("sent_ns")), "coordinator clock", 1)
            require(stamp >= previous, "Coordinator clock/order moved backwards")
            previous = stamp
        if kind == "start":
            require(name not in starts and type(row["pid"]) is int and row["pid"] > 0, "Duplicate/invalid executed role")
            starts[name] = row
        elif kind == "exit":
            require(name in starts and name not in exits and row["returncode"] == 0, "Missing or failed role exit")
            exits[name] = row
        elif kind == "event":
            event_positions.setdefault(name, []).append((position, row))
        elif kind == "command":
            command_positions.setdefault(name, []).append((position, row))
        else:
            require(name in exits and row["returncode"] == 0, "Unreaped/nonzero original role cleanup")
    require(set(starts) == {*names, "setup"} and set(exits) == set(starts), "Missing independently executed roles")
    require(len({row["pid"] for row in starts.values()}) == len(starts), "Setup and messaging actors share a PID")
    for name in ["setup", *names]:
        transcript = (directory / (name + ".stdout.txt")).read_text()
        require(transcript.endswith("\n"), "Unterminated original actor output")
        events = [load_json(line) for line in transcript.splitlines()]
        expected = [actors["setup"]] if name == "setup" else [actors[stage][name] for stage in ("ready", "warm", "done")]
        require(events == expected and events[0]["pid"] == starts[name]["pid"], "Original actor events/PID differ")
        require((directory / (name + ".stderr.txt")).read_bytes() == b"", "Successful role emitted stderr")
        actor = 0 if name in ("setup", "consumer") else int(name.split("-")[1])
        role = name if name in ("setup", "consumer") else "producer"
        args = load_json((directory / (name + ".command.json")).read_text())
        raw_path = None if name == "setup" else Path(args[args.index("--output") + 1])
        if raw_path is not None:
            require(raw_path.name == name + ".samples.bin", "Wrong original raw output path")
        expected_args = with_affinity(command(binary, role, request["profile"], case, session, raw_path, actor),
                                      (actor_cpus or {}).get(name))
        require(args == expected_args and starts[name]["argv"] == args, "Original executed command differs")
        if name == "setup":
            require(name not in event_positions and name not in command_positions and
                    load_json((directory / "setup.json").read_text()) == actors["setup"], "Setup evidence differs")
            continue
        require([row["value"] for _, row in event_positions.get(name, [])] == expected, "Observed actor events differ")
        commands = command_positions.get(name, [])
        require([row["value"] for _, row in commands] == ["PRELOAD", "START " + str(actors["t0_ns"]), "FINISH"],
                "Original phase commands differ")
        require(event_positions[name][0][0] < commands[0][0] < event_positions[name][1][0] < commands[1][0] <
                event_positions[name][2][0] < commands[2][0], "Actor phases interleaved incorrectly")
        require(commands[1][1]["sent_ns"] < actors["t0_ns"] <= expected[2]["phase_start_ns"] and
                expected[2]["phase_end_ns"] <= event_positions[name][2][1]["observed_ns"], "Invalid common clock barrier")
    require(max(event_positions[name][0][0] for name in names) < min(command_positions[name][0][0] for name in names),
            "Warmup started before all roles were ready")
    require(max(event_positions[name][1][0] for name in names) < min(command_positions[name][1][0] for name in names),
            "Measurement started before all live warmup completed")
    require(max(event_positions[name][2][0] for name in names) < min(command_positions[name][2][0] for name in names),
            "A transport was allowed to close before all roles completed")


def validate_attempt(directory, request, case, version, dependency, actor_cpus=None, expected_binary=None):
    actors = load_json((directory / "actors.json").read_text())
    count, warmup = case["inputs"], case["warmup"]
    # Worker protocol records do not echo pacing arguments. The transcript
    # still verifies the exact command line, and samples verify the schedule.
    dimensions = {key: value for key, value in case.items() if key not in ("burst_messages", "burst_gap_us")}
    counts = measured_counts(case)
    total = sum(counts)
    producers = ["producer-" + str(index) for index in range(count if case["layout"] == "distinct" else 1)]
    names = {"consumer", *producers}
    require(set(actors) == {"setup", "ready", "warm", "done", "t0_ns"}, "Unknown actor metadata")
    t0 = integer(actors["t0_ns"], "T0", 1)
    session = (actors["setup"].get("session_high"), actors["setup"].get("session_low"))
    public = request["profile"] != "nanomsg"
    ack = request["profile"].endswith("required")
    require(session != (0, 0) if public else session == (0, 0), "Wrong Session recording identity")
    setup = actors["setup"]
    require(setup["event"] == "SETUP" and setup["role"] == "setup" and setup["actor"] == 0 and
            setup["version"] == version and setup["profile"] == request["profile"] and
            setup["clock"] == "CLOCK_MONOTONIC" and setup["instrumentation_enabled"] is False and
            setup["row_bytes"] == ROW.size, "Wrong setup/version/clock/format")
    for field, expected in {**dimensions, **dependency}.items():
        require(setup[field] == expected, "Setup dimensions/dependency differ")
    integer(setup["pid"], "setup PID", 1)
    validate_transcripts(directory, actors, request, case, actor_cpus, expected_binary)
    for stage, event_name in (("ready", "READY"), ("warm", "WARM"), ("done", "DONE")):
        require(set(actors[stage]) == names, "Actor population changed")
        for name, event in actors[stage].items():
            require(event["event"] == event_name and event["profile"] == request["profile"] and
                    event["version"] == version and event["clock"] == "CLOCK_MONOTONIC" and
                    event["instrumentation_enabled"] is False and event["row_bytes"] == ROW.size,
                    "Wrong adapter/version/clock/format")
            require((event["session_high"], event["session_low"]) == session, "Worker changed Session identity")
            for field in ("nanomsg_version", "nanomsg_commit", "nanomsg_archive_sha256"):
                require(event[field] == dependency[field], "Dependency pin differs")
            for field, value in dimensions.items():
                require(event[field] == value, "Worker dimensions differ: " + field)
            role = "consumer" if name == "consumer" else "producer"
            actor = 0 if role == "consumer" else producers.index(name)
            require(event["role"] == role and type(event["actor"]) is int and event["actor"] == actor, "Wrong role/actor")
            integer(event["task"], "Task identity")
            integer(event["incarnation"], "Task incarnation")
            require((event["task"] > 0 and event["incarnation"] > 0) if public else
                    (event["task"] == 0 and event["incarnation"] == 0), "Wrong public/transport Task identity")
            require(type(event["pid"]) is int and event["pid"] > 0 and type(event["clock_resolution_ns"]) is int and
                    event["clock_resolution_ns"] > 0, "Invalid process/clock metadata")
            if stage != "ready":
                for field in ("pid", "task", "incarnation"):
                    require(event[field] == actors["ready"][name][field], "Role identity changed")
            if stage == "done":
                for field in ("phase_start_ns", "phase_end_ns", "user_ns", "system_ns", "minor_faults", "major_faults",
                              "measured_count", "acknowledgments"):
                    integer(event[field], field)
                require(event["t0_ns"] == t0 and t0 <= event["phase_start_ns"] < event["phase_end_ns"],
                        "Invalid measured actor window")
                expected = total if name == "consumer" or case["layout"] == "shared" else counts[actor]
                require(event["measured_count"] == expected and event["acknowledgments"] ==
                        (total if name == "consumer" and ack else 0), "Worker completion count differs")
    pids = [event["pid"] for event in actors["ready"].values()]
    require(len(set(pids)) == len(pids), "Independent roles reused one process")
    credit_study = "send_wait" in case
    produced, observed = {}, {}
    for actor_index, name in enumerate(producers):
        rows = read_samples(directory / (name + ".samples.bin"))
        assigned = set(range(count)) if case["layout"] == "shared" else {actor_index}
        require(len(rows) == sum(warmup + counts[index] for index in assigned), "Producer raw count differs")
        next_sequence = {index: 1 for index in assigned}
        previous_publication = 0
        for row in rows:
            input_index, sequence, logical, id_end, send_end, publication, incarnation, digest, backpressure, lookups, uncertain, send_start = row
            require(input_index in assigned and sequence == next_sequence[input_index] and
                    sequence <= warmup + counts[input_index], "Producer FIFO/count differs")
            next_sequence[input_index] += 1
            require(0 < logical <= id_end <= send_end and lookups == uncertain and lookups in (0, 1),
                    "Invalid producer timing/resolution boundary")
            require((id_end <= send_start <= send_end) if credit_study else send_start == 0,
                    "Invalid first send-call boundary")
            if case.get("send_wait") == "native":
                require(backpressure == 0, "Native wait performed an application-level retry")
            require(digest == packet_hash(input_index, sequence, logical, case["payload_bytes"]), "Producer payload hash differs")
            require((publication == previous_publication + 1 and incarnation == actors["ready"][name]["incarnation"] and
                     incarnation > 0) if public else (publication == 0 and incarnation == 0 and lookups == 0),
                    "Invalid public/transport publication identity")
            previous_publication = publication
            if sequence <= warmup:
                require(send_end < t0, "Warmup crossed into measured phase")
            else:
                require(actors["done"][name]["phase_start_ns"] <= logical <= send_end <=
                        actors["done"][name]["phase_end_ns"], "Producer sample outside measured window")
                if case.get("burst_gap_us"):
                    burst = 1 + (sequence - warmup - 1) // case["burst_messages"]
                    require(logical >= t0 + burst * case["burst_gap_us"] * 1000, "Publication preceded its offered burst")
            key = (input_index, sequence)
            require(key not in produced, "Duplicate producer acceptance")
            produced[key] = row
    consumers = read_samples(directory / "consumer.samples.bin")
    require(len(consumers) == count * warmup + total, "Consumer raw count differs")
    next_sequence = [1] * count
    for ordinal, row in enumerate(consumers, 1):
        input_index, sequence, logical, received, verified, ack_end, publication, incarnation, digest, global_ordinal, empty, receive_start = row
        require(input_index < count and sequence == next_sequence[input_index] and global_ordinal == ordinal,
                "Consumer input FIFO/global ordinal differs")
        next_sequence[input_index] += 1
        key = (input_index, sequence)
        require(key in produced and key not in observed and 0 < logical <= received <= verified,
                "Invalid/duplicate/unaccepted consumer delivery")
        require((0 < receive_start <= received) if credit_study else receive_start == 0,
                "Invalid successful receive-call boundary")
        if sequence > warmup and case.get("receive_stall_us"):
            require(receive_start >= t0 + (sequence - warmup) * case["receive_stall_us"] * 1000,
                    "Consumer released credit before the planned time")
        producer = produced[key]
        require((logical, publication, incarnation, digest) == (producer[2], producer[5], producer[6], producer[7]),
                "Producer/consumer payload or publication identity differs")
        require((ack_end >= verified) if ack else ack_end == 0, "Wrong consumer processing boundary")
        if sequence <= warmup:
            require(max(verified, ack_end) < t0 and ordinal <= count * warmup, "Live warmup barrier was not drained")
        else:
            require(ordinal > count * warmup and actors["done"]["consumer"]["phase_start_ns"] <= received and
                    max(verified, ack_end) <= actors["done"]["consumer"]["phase_end_ns"], "Consumer sample outside measured suffix")
        observed[key] = row
    require(set(produced) == set(observed), "Accepted and delivered populations differ")
    measured = {key: row for key, row in observed.items() if key[1] > warmup}
    end = max(event["phase_end_ns"] for event in actors["done"].values())
    cpu = sum(event["user_ns"] + event["system_ns"] for event in actors["done"].values())
    by_input = []
    prefix = max(1, total // 2)
    for index in range(count):
        selected = [row for (input_index, _), row in measured.items() if input_index == index]
        messages = counts[index]
        require(len(selected) == messages, "Missing measured input")
        finish = max(max(row[4], row[5], produced[(index, row[1])][4]) for row in selected)
        entry = dict(input=index, delivered=messages, service_share=messages / total,
                     completed_per_second=messages * 1000000000 / (finish - t0),
                     delivery=quantiles([row[3] - row[2] for row in selected]))
        if ack:
            entry["acknowledgment"] = quantiles([row[5] - row[2] for row in selected])
        # Service-position gaps expose finite-workload starvation better than
        # the final counts, which are prescribed by the offered volumes.
        positions = [row[9] for row in selected]
        entry["maximum_other_deliveries_between_turns"] = max((b - a - 1 for a, b in zip(positions, positions[1:])), default=0)
        if "skew" in case:
            entry["first_half_service_share"] = sum(position <= count * warmup + prefix for position in positions) / prefix
        by_input.append(entry)
    result = dict(request, case_values=case, status="complete", accepted=total, delivered=total,
                acknowledgments=total if ack else 0, pending=0, warmup_delivered=count * warmup,
                completed_per_second=total * 1000000000 / (end - t0),
                local_window_cpu_ns_per_publication=cpu / total, per_input=by_input,
                counters=dict(publication_status_lookups=sum(row[9] for key, row in produced.items() if key[1] > warmup),
                              uncertain_outcomes=sum(row[10] for key, row in produced.items() if key[1] > warmup)),
                local_window_resources={name: {field: event[field] for field in ("user_ns", "system_ns", "minor_faults", "major_faults")}
                           for name, event in actors["done"].items()})
    if credit_study:
        result["credit_wait"] = credit_observations(produced, observed, warmup, case)
    return result


def credit_observations(produced, observed, warmup, case):
    """Bracket credit release with the successful receive call for n - capacity."""
    lower, upper = [], []
    offered_calls = [row for (_, sequence), row in produced.items() if sequence > warmup]
    for row in offered_calls:
        predecessor = row[1] - case["ring_slots"]
        release = observed.get((row[0], predecessor))
        if predecessor <= warmup or release is None:
            continue
        send_end, send_start = row[4], row[11]
        receive_end, receive_start = release[3], release[11]
        require(receive_start <= send_end, "Accepted sequence preceded the receive that made its credit available")
        # This subset can prove the send was pending before its qualifying
        # receive began. A release within the overlapping calls can be later
        # than receive start and earlier than receive return.
        if send_start <= receive_start:
            lower.append(max(0, send_end - receive_end))
            upper.append(send_end - receive_start)
    require(not case.get("receive_stall_us") or upper, "The paced peer did not exercise a pending credit wait")
    return dict(proven_credit_waits=len(upper), application_queue_full_retries=sum(row[8] for row in offered_calls),
                credit_to_accept_lower=quantiles(lower) if lower else {},
                credit_to_accept_upper=quantiles(upper) if upper else {})


def archive_attempt(directory, output, number):
    target = output / "raw" / f"attempt-{number:04d}.tar.gz"
    with tarfile.open(target, "w:gz") as archive:
        for path in sorted(directory.iterdir()):
            require(path.is_file() and not path.is_symlink(), "Nonregular retained attempt evidence")
            archive.add(path, arcname=path.name, recursive=False)
    return str(target.relative_to(output)), sha256(target)


def extract_attempt(path, directory):
    with tarfile.open(path, "r:gz") as archive:
        names = set()
        for member in archive.getmembers():
            require(member.isfile() and member.name == Path(member.name).name and member.name not in names and
                    member.size <= 512 * 1024 * 1024, "Invalid retained archive member")
            names.add(member.name)
            content = archive.extractfile(member)
            require(content is not None, "Missing archive member data")
            with (directory / member.name).open("xb") as stream:
                shutil.copyfileobj(content, stream)


def reconstruct(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["source_after"] == manifest["source"] and
            manifest["executable_sha256_before"] == manifest["executable_sha256_after"] == manifest["build"]["sha256"]["executable"],
            "Source/executable provenance changed")
    require(manifest["dependency"] == ipc.pinned_dependency(), "Dependency pin differs from the qualified adapter")
    for name, digest in manifest["build"]["sha256"].items():
        if name not in ("angaria.a", "nanomsg.a", "executable"):
            require(name == Path(name).name and sha256(output / "provenance" / name) == digest, "Build provenance hash differs")
    require(manifest["format"] == "angaria-source-selection-v1" and manifest["complete"] is True and
            not manifest["failures"], "Incomplete/failed Source study is not qualified")
    cases, attempts = plan(**manifest["plan_options"])
    require(cases == manifest["cases"] and attempts == manifest["attempts"], "Frozen plan changed")
    stored = [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()]
    require(len(stored) == len(attempts) and len(manifest["raw_sha256"]) == len(attempts), "Attempt population changed")
    reports = []
    for request, expected in zip(attempts, stored):
        raw = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(raw in manifest["raw_sha256"] and sha256(output / raw) == manifest["raw_sha256"][raw], "Raw archive hash differs")
        with tempfile.TemporaryDirectory(prefix="asrc-verify-") as temporary:
            directory = Path(temporary)
            extract_attempt(output / raw, directory)
            report = validate_attempt(directory, request, cases[request["case"]], manifest["source"]["version"], manifest["dependency"])
        require(report == expected, "Reconstructed report changed: " + str(request))
        reports.append(report)
    return manifest, reports


def summary_rows(manifest, reports):
    rows = []
    for case in manifest["cases"]:
        for profile in manifest.get("plan_options", {}).get("profiles", PROFILES):
            selected = [report for report in reports if report["case"] == case and report["profile"] == profile]
            require(selected, "Missing case/profile")
            first = selected[0]["case_values"]
            for input_index in range(first["inputs"]):
                samples = [report["per_input"][input_index] for report in selected]
                metrics = dict(delivery_p50_us=[row["delivery"]["p50_ns"] / 1000 for row in samples],
                               delivery_p99_us=[row["delivery"]["p99_ns"] / 1000 for row in samples],
                               input_completed_per_second=[row["completed_per_second"] for row in samples],
                               aggregate_completed_per_second=[row["completed_per_second"] for row in selected])
                if profile.endswith("required"):
                    metrics["ack_p99_us"] = [row["acknowledgment"]["p99_ns"] / 1000 for row in samples]
                if "skew" in first:
                    for metric in ("first_half_service_share", "maximum_other_deliveries_between_turns"):
                        metrics[metric] = [row[metric] for row in samples]
                for metric, values in metrics.items():
                    rows.append(dict(case=case, profile=profile, input=input_index, metric=metric,
                                     runs=len(values), samples_per_attempt=measured_counts(first)[input_index],
                                     median=statistics.median(values),
                                     minimum=min(values), maximum=max(values), attempt_values=values))
    return rows


def publish_summary(output, manifest, reports, compare=False):
    interpretation = "Per-run per-input quantiles; no pooling or timing exclusions. Equal final service shares are workload counts, not proof of readiness fairness."
    if manifest["plan_options"].get("skew", 1) != 1:
        interpretation = ("Per-run per-input quantiles; no pooling or timing exclusions. First-half shares are observed "
                          "delivery positions with variable readiness; final shares are prescribed by the offered volumes.")
    summary = dict(format="angaria-source-summary-v1", rows=summary_rows(manifest, reports),
                   interpretation=interpretation)
    path = output / "summary.json"
    if compare:
        require(path.is_file() and load_json(path.read_text()) == summary, "Summary differs from reconstructed raw evidence")
    else:
        write_json(path, summary)
    buffer = io.StringIO(newline="")
    fields = ("case", "profile", "input", "metric", "runs", "samples_per_attempt", "median", "minimum", "maximum")
    writer = csv.DictWriter(buffer, fieldnames=fields, lineterminator="\n")
    writer.writeheader()
    writer.writerows({field: row[field] for field in fields} for row in summary["rows"])
    csv_path = output / "comparison.csv"
    if compare:
        require(csv_path.read_text() == buffer.getvalue(), "Comparison table differs from raw evidence")
    else:
        csv_path.write_text(buffer.getvalue())
    return summary


def render(output, manifest, reports):
    # Reconstruction precedes every figure. Published summaries cannot replace
    # missing binary evidence, and each dot represents one independent attempt.
    summary = publish_summary(output, manifest, reports, compare=True)
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    colors = dict(zip(PROFILES + FAIR_PROFILES + WEIGHTED_PROFILES,
                      ("#168469", "#356eab", "#5a9d73", "#8264ac", "#cc702d", "#a13f68", "#7b5c22",
                       "#4c405d", "#246f81")))
    figures = []
    for layout in manifest["plan_options"]["layouts"]:
        for metric, title, ylabel in (("aggregate_completed_per_second", "Verified completed throughput", "Messages/second"),
                                      ("delivery_p50_us", "Per-input delivery p50", "Microseconds"),
                                      ("delivery_p99_us", "Per-input delivery p99", "Microseconds")):
            fig, ax = plt.subplots(figsize=(11, 6))
            for profile_index, profile in enumerate(manifest["plan_options"].get("profiles", PROFILES)):
                matched = [row for row in summary["rows"] if row["metric"] == metric and row["profile"] == profile and
                           manifest["cases"][row["case"]]["layout"] == layout]
                if metric == "aggregate_completed_per_second":
                    matched = [row for row in matched if row["input"] == 0]
                for row in matched:
                    count = manifest["cases"][row["case"]]["inputs"]
                    position = math.log2(count) + (profile_index - 2) * 0.12
                    if metric != "aggregate_completed_per_second":
                        position += (row["input"] - (count - 1) / 2) * 0.007
                    ax.plot([position] * len(row["attempt_values"]), row["attempt_values"], "o", color=colors[profile], alpha=0.4, markersize=3)
                    ax.errorbar(position, row["median"], yerr=[[row["median"] - row["minimum"]], [row["maximum"] - row["median"]]],
                                color=colors[profile], fmt="o", capsize=3, markersize=4)
                ax.plot([], [], "o", color=colors[profile], label=profile)
            counts = manifest["plan_options"]["inputs"]
            ax.set_xticks([math.log2(count) for count in counts], [str(count) for count in counts])
            ax.set_xlabel("Source input count")
            ax.set_ylabel(ylabel)
            ax.set_title(title + " — " + layout + " producers\n" + manifest["host_label"])
            ax.set_yscale("log" if metric == "aggregate_completed_per_second" else "symlog", **({} if metric == "aggregate_completed_per_second" else {"linthresh": 1}))
            if metric != "aggregate_completed_per_second":
                # Error bars autoscale before the axis transform changes. Set
                # physical nonnegative limits explicitly so no tail is clipped.
                maximum = max(row["maximum"] for row in summary["rows"]
                              if row["metric"] == metric and manifest["cases"][row["case"]]["layout"] == layout)
                ax.set_ylim(0, max(1.0, maximum * 1.4))
            ax.grid(axis="y", alpha=0.2)
            ax.legend(fontsize=9)
            fig.text(0.5, 0.02, "Dots: all attempts; bars: median/full range. Latency retains separate input populations.\nAngaria records replay; required mode adds processing ACK. Nanomsg is unrecorded/unacknowledged; buffering differs.", ha="center", fontsize=8)
            fig.tight_layout(rect=(0, 0.08, 1, 1))
            for suffix in ("png", "svg"):
                name = layout + "-" + metric + "." + suffix
                fig.savefig(output / name, dpi=160)
                figures.append(name)
            plt.close(fig)
    write_json(output / "figures.json", dict(files=figures, source_commit=manifest["source"]["commit"],
                                            renderer_sha256=sha256(Path(__file__))))


def collect(options):
    binary, output = options.binary.resolve(), options.output.resolve()
    require(not output.exists(), "Refusing to replace a retained study")
    source = frozen_source(options.source_commit)
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    _, build = provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        path = binary.parent / "CMakeFiles" / "angaria_source_selection_comparison.dir" / name
        require(path.is_file(), "Missing new benchmark's actual build provenance: " + name)
        shutil.copyfile(path, output / "provenance" / ("angaria_source_selection_comparison-" + name))
        build["sha256"]["angaria_source_selection_comparison-" + name] = sha256(path)
    plan_options = dict(inputs=options.inputs or ([1, 2] if options.smoke else [1, 2, 4, 8]),
                        layouts=options.layouts, rotations=options.rotations or (1 if options.smoke else 3),
                        messages=options.messages or (32 if options.smoke else 16384),
                        warmup=options.warmup if options.warmup is not None else (8 if options.smoke else 4096),
                        payload_bytes=options.payload_bytes, ring_slots=options.ring_slots, budget_ms=options.budget_ms)
    if options.profiles is not None:
        plan_options["profiles"] = options.profiles
    if options.skew != 1:
        plan_options["skew"] = options.skew
    if options.random_seed is not None:
        plan_options["random_seed"] = options.random_seed
    cases, attempts = plan(**plan_options)
    workload = "Concurrent saturated offers; actual readiness varies. Equal priority1. Both public modes record replay; nanomsg provides no recording/application ACK."
    if options.skew != 1:
        workload = (f"Input 0 has rank {options.skew} and offers {options.skew} times as many measured messages "
                    "(rounding up others); other inputs have rank 1. Distinct producers start together and "
                    "saturate independently; shared producers interleave these proportions. Actual readiness varies. "
                    "Both public modes record replay; nanomsg provides no recording/application ACK.")
    manifest = dict(format="angaria-source-selection-v1", complete=False, source=source, build=build,
                    dependency=ipc.pinned_dependency(), host_label=options.host_label, plan_options=plan_options,
                    cases=cases, attempts=attempts, failures=[], raw_sha256={}, smoke=options.smoke,
                    started_utc=datetime.now(timezone.utc).isoformat(),
                    resource_accounting="Each role CPU/fault window ends at its own measured loop completion, excluding post-DONE nanomsg background drain; this is not full transport CPU accounting.",
                    workload=workload,
                    order="Fixed cyclic profile rotations. Fewer rotations than profiles leave positions unbalanced.",
                    collection_command=sys.argv, executable_sha256_before=sha256(binary))
    write_json(output / "manifest.json", manifest)
    reports = []
    failure = None
    for request in attempts:
        with tempfile.TemporaryDirectory(prefix="asrc-attempt-") as temporary:
            directory = Path(temporary)
            error = None
            try:
                execute(binary, request, cases[request["case"]], directory, options.timeout, options.start_lead_ms)
                report = validate_attempt(directory, request, cases[request["case"]], source["version"], manifest["dependency"])
                reports.append(report)
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(report, sort_keys=True, allow_nan=False) + "\n")
            except BaseException as caught:
                error = repr(caught)
                manifest["failures"].append(dict(request, error=error))
                (directory / "failure.txt").write_text(error + "\n")
            finally:
                raw, digest = archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][raw] = digest
                write_json(output / "manifest.json", manifest)
            if error:
                failure = error
                break
        print(f"Retained attempt {request['attempt']}/{len(attempts)}", flush=True)
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    manifest["executable_sha256_after"] = sha256(binary)
    require(manifest["executable_sha256_after"] == manifest["executable_sha256_before"], "Executable changed during collection")
    manifest["source_after"] = frozen_source(options.source_commit)
    require(manifest["source_after"] == source, "Source changed during collection")
    manifest["complete"] = failure is None and len(reports) == len(attempts)
    write_json(output / "manifest.json", manifest)
    require(manifest["complete"], "Study has retained failure: " + str(failure))
    publish_summary(output, manifest, reports)
    if not options.no_plots:
        # Strictly reconstruct the published population before plotting.
        checked_manifest, checked_reports = reconstruct(output)
        render(output, checked_manifest, checked_reports)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("binary", type=Path)
    collection.add_argument("--source-commit", required=True)
    collection.add_argument("--output", type=Path, required=True)
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--inputs", type=lambda value: [int(part) for part in value.split(",")])
    collection.add_argument("--layouts", type=lambda value: value.split(","), default=list(LAYOUTS))
    collection.add_argument("--rotations", type=int)
    collection.add_argument("--messages", type=int)
    collection.add_argument("--warmup", type=int)
    collection.add_argument("--payload-bytes", type=int, default=64)
    collection.add_argument("--ring-slots", type=int, default=8)
    collection.add_argument("--budget-ms", type=int, default=60000)
    collection.add_argument("--profiles", type=lambda value: value.split(","),
                            help="Comma-separated subset of the Strict, RoundRobin, Fair, WeightedRandom, or nanomsg profiles")
    collection.add_argument("--skew", type=int, default=1,
                            help="Input 0 priority and offered volume ratio (1–255); other inputs have priority 1")
    collection.add_argument("--random-seed", type=int,
                            help="Explicit unsigned 64-bit seed required when measuring WeightedRandom")
    collection.add_argument("--timeout", type=int, default=120)
    collection.add_argument("--start-lead-ms", type=int, default=100)
    collection.add_argument("--smoke", action="store_true")
    collection.add_argument("--no-plots", action="store_true")
    for action in ("verify", "render"):
        subparser = commands.add_parser(action)
        subparser.add_argument("output", type=Path)
    options = parser.parse_args()
    if options.action == "collect":
        require(options.timeout > 0 and 1 <= options.start_lead_ms <= 10000, "Invalid control bounds")
        collect(options)
    else:
        output = options.output.resolve()
        manifest, reports = reconstruct(output)
        publish_summary(output, manifest, reports, compare=True)
        if options.action == "render":
            render(output, manifest, reports)
        print("Verified", len(reports), "attempts from retained raw samples; no timing exclusions.")


if __name__ == "__main__":
    try:
        main()
    except Exception as error:
        raise SystemExit(str(error))
