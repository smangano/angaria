#!/usr/bin/env python3
"""Retain and reconstruct configured-loss IPC trials without counting gaps as delivery.

Every accepted publication must be represented by one delivered message or an
exact, nonoverlapping gap range. Timed populations retain live warmup, original
process transcripts and raw sidecars. This is a transport/policy comparison;
nanomsg does not provide recording, processing acknowledgments or loss markers.
"""
import argparse
from datetime import datetime, timezone
from functools import lru_cache
import json
import os
from pathlib import Path
import shutil
import statistics
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import producer_log_append_study as common
import recorded_connection_study as provenance
import source_selection_study as source
import run_ipc_comparison as ipc

ROOT = Path(__file__).resolve().parents[1]
PROFILES = ("recover-none", "recover-required", "loss-none", "loss-required", "nanomsg")
ROW = struct.Struct("<12Q")
PACKET_MAGIC = 0x414E47414C4F5331
MIXED_PAYLOAD_LENGTHS = (64, 129, 511, 1024)
SCRIPT_INPUTS = ("benchmarks/loss_study.py", "benchmarks/source_selection_study.py",
                 "benchmarks/producer_log_append_study.py", "benchmarks/recorded_connection_study.py",
                 "benchmarks/run_ipc_comparison.py", "benchmarks/run_native.py")
require, load_json, write_json, sha256 = common.require, common.load_json, common.write_json, common.sha256


def plan(inputs=(1, 2), delays=(0, 50), rotations=3, messages=4096, warmup=256,
         payload_bytes=64, ring_slots=64, budget_ms=60000, profiles=PROFILES):
    require(inputs and len(inputs) == len(set(inputs)) and all(type(n) is int and 1 <= n <= 8 for n in inputs),
            "Invalid bounded input counts")
    require(delays and len(delays) == len(set(delays)) and all(type(n) is int and 0 <= n <= 1000 for n in delays),
            "Invalid consumer delays")
    require(profiles and len(profiles) == len(set(profiles)) and set(profiles) <= set(PROFILES), "Invalid profiles")
    for name, value, low, high in (("rotations", rotations, 1, 10), ("messages", messages, 1, 65536),
                                   ("warmup", warmup, 0, 4096), ("payload bytes", payload_bytes, 64, 4096),
                                   ("ring slots", ring_slots, 1, 65536), ("budget ms", budget_ms, 1, 120000)):
        require(type(value) is int and low <= value <= high, "Invalid " + name)
    require(payload_bytes % 8 == 0, "Payload must contain complete uint64 fields")
    cases = {}
    for count in inputs:
        for delay in delays:
            name = f"shared-n{count}-p{payload_bytes}-k{ring_slots}-delay{delay}"
            cases[name] = dict(inputs=count, consumer_delay_ms=delay, messages=messages, warmup=warmup,
                               payload_bytes=payload_bytes, ring_slots=ring_slots, budget_ms=budget_ms)
    attempts = []
    for case_index, name in enumerate(cases):
        for rotation in range(rotations):
            offset = (case_index + rotation) % len(profiles)
            for position, profile in enumerate(profiles[offset:] + profiles[:offset], 1):
                attempts.append(dict(attempt=len(attempts) + 1, case=name, profile=profile,
                                     rotation=rotation + 1, position=position))
    return cases, attempts


def command(binary, role, profile, case, session, output=None):
    result = [str(binary), "--role", role, "--profile", profile, "--directory", str(session)]
    for name, value in case.items():
        result += ["--" + name.replace("_", "-"), str(value)]
    if output is not None:
        result += ["--output", str(output)]
    return result


def frozen_source(commit):
    result = provenance.source_snapshot(commit)
    for name in SCRIPT_INPUTS:
        original = subprocess.check_output(["git", "show", commit + ":" + name], cwd=ROOT)
        require((ROOT / name).read_bytes() == original, "Unfrozen loss study helper: " + name)
        result["sha256"][name] = sha256(ROOT / name)
    result["version"] = (ROOT / "VERSION").read_text().strip()
    return result


def execute(binary, request, case, output, timeout, lead_ms, cpu_pair=None, retain_log_header=False, *, worker_factory=None):
    workers = (worker_factory or source.Workers)(output, timeout)
    try:
        with tempfile.TemporaryDirectory(prefix="aloss-", dir="/tmp") as temporary:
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
            require(setup.returncode == 0, "Setup failed; original output retained")
            setup_lines = stdout.decode().splitlines()
            require(len(setup_lines) == 1, "Setup must emit exactly one result")
            setup_event = load_json(setup_lines[0])
            require(setup_event["event"] == "SETUP" and setup_event["pid"] == setup.pid, "Wrong setup result")
            write_json(output / "setup.json", setup_event)
            for role in ("consumer", "producer"):
                arguments = command(binary, role, request["profile"], case, session, output / (role + ".bin"))
                if cpu_pair:
                    arguments = ["taskset", "--cpu-list", str(cpu_pair[0 if role == "producer" else 1]), *arguments]
                workers.start(role, arguments)
            ready = workers.events({role: "READY" for role in ("consumer", "producer")})
            require(ready["consumer"]["pid"] != ready["producer"]["pid"], "Actors must be independent processes")
            affinity = {role: sorted(os.sched_getaffinity(event["pid"])) for role, event in ready.items()} if hasattr(os, "sched_getaffinity") else None
            if cpu_pair:
                require(affinity == {"producer": [cpu_pair[0]], "consumer": [cpu_pair[1]]}, "Worker CPU placement differs from requested pair")
            write_json(output / "affinity.json", dict(requested=cpu_pair, observed=affinity))
            workers.send(("consumer", "producer"), "WARMUP")
            workers.events({role: "WARM" for role in ("consumer", "producer")})
            t0 = ipc.clock_ns() + lead_ms * 1_000_000
            workers.send(("consumer", "producer"), "START " + str(t0))
            done = workers.events({role: "DONE" for role in ("consumer", "producer")})
            write_json(output / "done.json", done)
            workers.send(("consumer", "producer"), "FINISH")
            workers.exited()
            if retain_log_header and request["profile"] != "nanomsg":
                # Sealing also creates empty logs for Tasks with no writer.
                headers = []
                for path in session.glob("producer-*.messages.ang"):
                    with path.open("rb") as log:
                        header = log.read(4096)
                    require(len(header) == 4096, "Truncated native producer log header")
                    if struct.unpack_from("<Q", header, 256)[0] > len(header):
                        headers.append(header)
                require(len(headers) == 1, "Expected one nonempty producer log after the direct trial")
                (output / "producer-log-header.bin").write_bytes(headers[0])
    finally:
        workers.close()


def raw_rows(path):
    data = path.read_bytes()
    require(len(data) >= 16 and data[:8] == b"ANGLOSS1", "Wrong loss sidecar header")
    count, = struct.unpack_from("<Q", data, 8)
    require(len(data) == 16 + count * ROW.size, "Truncated or extended loss sidecar")
    return [ROW.unpack_from(data, 16 + index * ROW.size) for index in range(count)]


def packet_digest(packet):
    result = 14695981039346656037
    for byte in packet:
        result = ((result ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return result


@lru_cache(maxsize=1024)
def expected_body_digest(count, phase):
    return packet_digest(bytes((phase + index) & 255 for index in range(40, count)))


def expected_payload_hash(case, input_id, sequence, start):
    # Independently construct the expected bytes rather than accepting
    # matching producer/consumer digest claims as validation.
    count = case["payload_bytes"]
    if case.get("payload_schedule") == "mixed":
        count = MIXED_PAYLOAD_LENGTHS[(sequence - 1) % len(MIXED_PAYLOAD_LENGTHS)]
    phase = (input_id * 17 + sequence * 31) & 255
    if case.get("payload_work") == "precomputed":
        return expected_body_digest(count, phase)
    packet = struct.pack("<5Q", PACKET_MAGIC, input_id, sequence, start, count)
    packet += bytes((phase + index) & 255 for index in range(40, count))
    return packet_digest(packet)


def loss_quantiles(values):
    result = source.quantiles(values)
    # A delayed freshness window may deliver only K samples. Retain its median
    # and maximum rather than presenting one or two values as a strong tail.
    if len(values) < 1000:
        result.pop("p99_ns", None)
    return result


def authenticated_done(directory, version):
    control = [load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    starts = {item["worker"]: item for item in control if item["kind"] == "start"}
    require(set(starts) == {"setup", "producer", "consumer"}, "Missing/extra actor")
    require(len({item["pid"] for item in starts.values()}) == 3, "Actor process identities overlap")
    done = load_json((directory / "done.json").read_text())
    for role in ("producer", "consumer"):
        records = [load_json(line) for line in (directory / (role + ".stdout.txt")).read_text().splitlines()]
        observed = [item["value"] for item in control if item["kind"] == "event" and item["worker"] == role]
        require(records == observed and [item["event"] for item in records] == ["READY", "WARM", "DONE"],
                "Actor transcript differs from control or has incomplete/extra events")
        require(all(item["role"] == role and item["pid"] == starts[role]["pid"] and item["version"] == version
                    for item in records), "Actor identity/version changed")
        require(done[role] == records[-1], "Derived DONE record differs from original stdout")
        require(all(type(done[role].get(name)) is int and done[role][name] >= 0
                    for name in ("pid", "t0_ns", "active_start_ns", "end_ns", "cpu_ns")), "Invalid actor counters/clocks")
        commands = [item for item in control if item["kind"] == "command" and item["worker"] == role]
        require([item["value"].split()[0] for item in commands] == ["WARMUP", "START", "FINISH"],
                "Unexpected control history")
        t0 = int(commands[1]["value"].split()[1])
        require(commands[1]["sent_ns"] < t0 == done[role]["t0_ns"] <= done[role]["active_start_ns"] < done[role]["end_ns"],
                "Measured clock barrier or duration is invalid")
        require(any(item["kind"] == "exit" and item["worker"] == role and item["returncode"] == 0 for item in control),
                "Missing successful actor exit")
    require(done["producer"]["t0_ns"] == done["consumer"]["t0_ns"], "Actors did not share a start barrier")
    setup = load_json((directory / "setup.json").read_text())
    require(setup == load_json((directory / "setup.stdout.txt").read_text()) and
            setup["pid"] == starts["setup"]["pid"] and setup["version"] == version, "Setup transcript changed")
    affinity = load_json((directory / "affinity.json").read_text())
    if affinity["requested"] is not None:
        require(affinity["observed"] == {"producer": [affinity["requested"][0]], "consumer": [affinity["requested"][1]]},
                "Retained actor CPU placement differs")
        for role, cpu in (("producer", affinity["requested"][0]), ("consumer", affinity["requested"][1])):
            require(starts[role]["argv"][:3] == ["taskset", "--cpu-list", str(cpu)], "Actor command lacks recorded affinity")
    return done


def validate_attempt(directory, request, case, version, *, payload_hash_for=expected_payload_hash,
                     embedded_timestamp=True):
    done = authenticated_done(directory, version)
    require(done["consumer"]["active_start_ns"] >= done["consumer"]["t0_ns"] +
            case["consumer_delay_ms"] * 1_000_000, "Consumer started before its configured delay elapsed")
    final, warmup = case["messages"] + case["warmup"], case["warmup"]
    accepted = raw_rows(directory / "producer.bin")
    received = raw_rows(directory / "consumer.bin")
    require(len(accepted) == final * case["inputs"], "Missing or extra accepted publications")
    publications = {}
    next_accepted = [1] * case["inputs"]
    previous_send_end = 0
    for ordinal, row in enumerate(accepted, 1):
        kind, input_id, first, last, start, end, ack, publication, incarnation, payload_hash, pressure, reserved = row
        require(kind == 2 and input_id < case["inputs"] and first == last == next_accepted[input_id] and
                0 < start <= end <= done["producer"]["end_ns"] and start >= previous_send_end and ack == reserved == 0 and
                publication > 0 and incarnation > 0, "Invalid accepted population/row")
        next_accepted[input_id] += 1
        previous_send_end = end
        require(payload_hash == payload_hash_for(case, input_id, first, start), "Accepted payload hash differs from exact bytes")
        if request["profile"] != "nanomsg":
            require(publication == ordinal and incarnation == accepted[0][8], "Native publication identity is not unique/ordered")
        publications[input_id, first] = row
        if first > warmup:
            require(start >= done["producer"]["active_start_ns"], "Measured publication precedes active producer")
        else:
            require(end <= done["producer"]["t0_ns"], "Warmup publication crosses measured start barrier")
    require(next_accepted == [final + 1] * case["inputs"], "Accepted Queue coverage is incomplete")
    covered, delivered, gaps = [0] * case["inputs"], [[] for _ in range(case["inputs"])], [[] for _ in range(case["inputs"])]
    last_completed = 0
    next_ordinal = [1, 1]
    anchors = [None] * case["inputs"]
    for row in received:
        kind, input_id, first, last, start, observed, ack, publication, incarnation, payload_hash, ordinal, empty = row
        require(input_id < case["inputs"] and first == covered[input_id] + 1 and first <= last <= final and
                0 < observed <= done["consumer"]["end_ns"] and observed >= last_completed,
                "Invalid/missing/overlapping received Queue coverage or timestamp")
        last_completed = observed
        stage = int(first > warmup)
        if stage:
            require(observed >= done["consumer"]["active_start_ns"], "Measured receive precedes active consumer")
        else:
            require(observed <= done["consumer"]["t0_ns"], "Warmup receive crosses measured start barrier")
        require(ordinal == next_ordinal[stage], "Result ordinal skipped or duplicated")
        next_ordinal[stage] += 1
        if kind == 1:
            require(request["profile"].startswith("loss-") and start == ack == publication == incarnation == payload_hash == 0,
                    "Non-loss profile emitted gap or gap forged a message")
            # Warmup and measurement are separate barriers, so a gap must not
            # straddle them and silently rewrite the measured population.
            require(last <= warmup or first > warmup, "Gap crosses measured start barrier")
            require(anchors[input_id] is None and last < (warmup if first <= warmup else final),
                    "Gap overwrites a protected anchor or has no accepted resume message")
            require(publications[input_id, last + 1][4] <= observed,
                    "Gap resume anchor had not begun acceptance before its notification")
            anchors[input_id] = last + 1
            if first > warmup:
                gaps[input_id].append(row)
        else:
            require(kind == 0 and first == last, "Invalid delivered row")
            require(anchors[input_id] is None or first == anchors[input_id], "Protected anchor was not delivered")
            anchors[input_id] = None
            producer = publications[input_id, first]
            wire_start = producer[4] if embedded_timestamp else 0
            require(start == wire_start and producer[4] <= observed and
                    (publication, incarnation, payload_hash) == (producer[7], producer[8], producer[9]),
                    "Delivered identity/payload differs from accepted publication")
            require((observed <= ack <= done["consumer"]["end_ns"]) if request["profile"].endswith("-required") else ack == 0,
                    "Processing acknowledgment timestamp/mode differs")
            if ack:
                last_completed = ack
                require(stage or ack <= done["consumer"]["t0_ns"], "Warmup acknowledgment crosses measured start barrier")
            if first > warmup:
                # Application fixtures carry no timing metadata. Correlate them
                # with the authenticated producer sample for this FIFO sequence.
                delivered[input_id].append(row if embedded_timestamp else (*row[:4], producer[4], *row[5:]))
        covered[input_id] = last
    require(covered == [final] * case["inputs"], "Accepted publications lack exact message/gap coverage")
    t0 = done["producer"]["t0_ns"]
    producer_seconds = (done["producer"]["end_ns"] - t0) / 1e9
    consumer_seconds = (done["consumer"]["end_ns"] - t0) / 1e9
    active_seconds = (done["consumer"]["end_ns"] - done["consumer"]["active_start_ns"]) / 1e9
    per_input = []
    for input_id, rows in enumerate(delivered):
        lost = sum(row[3] - row[2] + 1 for row in gaps[input_id])
        require(len(rows) + lost == case["messages"], "Measured delivery/loss arithmetic differs")
        per_input.append(dict(input=input_id, delivered=len(rows), lost=lost, gap_notifications=len(gaps[input_id]),
                              delivered_per_second=len(rows) / consumer_seconds,
                              delivery_latency=loss_quantiles([row[5] - row[4] for row in rows]) if rows else None,
                              completion_latency=loss_quantiles([row[6] - row[4] for row in rows])
                              if rows and request["profile"].endswith("-required") else None))
    count = sum(len(rows) for rows in delivered)
    return dict(request=request, accepted=case["messages"] * case["inputs"], delivered=count,
                lost=sum(row["lost"] for row in per_input), accepted_per_second=case["messages"] * case["inputs"] / producer_seconds,
                delivered_per_second=count / consumer_seconds, active_delivered_per_second=count / active_seconds,
                consumer_active_ns=done["consumer"]["end_ns"] - done["consumer"]["active_start_ns"],
                producer_finished_before_consumer_active=done["producer"]["end_ns"] <= done["consumer"]["active_start_ns"],
                completion_semantics="Each delivered message was verified and its processing ACK returned" if request["profile"].endswith("-required") else
                    "Delivered messages were verified; no processing ACK is provided",
                producer_cpu_ns=done["producer"]["cpu_ns"], consumer_cpu_ns=done["consumer"]["cpu_ns"], per_input=per_input)


def summarize(output, manifest, reports):
    rows = []
    for case in manifest["cases"]:
        for profile in manifest["plan_options"]["profiles"]:
            population = [item for item in reports if item["request"]["case"] == case and item["request"]["profile"] == profile]
            if not population:
                continue
            row = dict(case=case, profile=profile, attempts=len(population), per_input=[])
            for metric in ("delivered_per_second", "active_delivered_per_second", "consumer_active_ns", "delivered", "lost", "accepted_per_second"):
                values = [item[metric] for item in population]
                row[metric] = dict(median=statistics.median(values), minimum=min(values), maximum=max(values), values=values)
            for input_id in range(manifest["cases"][case]["inputs"]):
                values = [item["per_input"][input_id] for item in population]
                row["per_input"].append(dict(input=input_id, delivered=[item["delivered"] for item in values],
                                             lost=[item["lost"] for item in values],
                                             latency_samples=[item["delivery_latency"]["count"] if item["delivery_latency"] else 0 for item in values],
                                             p50_ns=[item["delivery_latency"]["p50_ns"] for item in values if item["delivery_latency"]],
                                             maximum_ns=[item["delivery_latency"]["maximum_ns"] for item in values if item["delivery_latency"]],
                                             p99_ns=[item["delivery_latency"]["p99_ns"] for item in values if item["delivery_latency"] and "p99_ns" in item["delivery_latency"]]))
            rows.append(row)
    result = dict(format="angaria-loss-summary-v1", source=manifest["source"]["commit"],
                  host_label=manifest["host_label"], rows=rows,
                  interpretation="Accepted throughput and delivered-message throughput are separate. Gaps resolve delivery eligibility, never certify processing. Delay-inclusive latency and completion include the configured consumer pause. Active delivery rate excludes that pause; skipped records are not completed messages.")
    write_json(output / "summary.json", result)
    return result


def collect(options):
    binary, output = options.binary.resolve(strict=True), options.output.resolve()
    require(not output.exists(), "Choose a new output; existing evidence is never overwritten")
    snapshot = frozen_source(options.source_commit)
    require(1 <= options.timeout <= 300 and 1 <= options.start_lead_ms <= 1000, "Invalid coordinator timing bounds")
    if options.cpu_pair:
        require(sys.platform.startswith("linux") and len(options.cpu_pair) == 2 and len(set(options.cpu_pair)) == 2 and
                all(type(cpu) is int and cpu >= 0 for cpu in options.cpu_pair), "CPU pair requires two distinct Linux CPUs")
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    _, build = provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        path = binary.parent / "CMakeFiles/angaria_loss_comparison.dir" / name
        require(path.is_file(), "Missing loss adapter compilation/link provenance")
        destination = output / "provenance" / ("angaria_loss_comparison-" + name)
        shutil.copyfile(path, destination)
        build["sha256"][destination.name] = sha256(destination)
    plan_options = {name: getattr(options, name) for name in ("inputs", "delays", "rotations", "messages", "warmup",
                                                             "payload_bytes", "ring_slots", "budget_ms", "profiles")}
    cases, attempts = plan(**plan_options)
    manifest = dict(format="angaria-loss-study-v1", complete=False, source=snapshot, build=build,
                    dependency=ipc.pinned_dependency(), host_label=options.host_label, plan_options=plan_options,
                    cases=cases, attempts=attempts, raw_sha256={}, failures=[], started_utc=datetime.now(timezone.utc).isoformat(),
                    command=sys.argv, executable_sha256_before=sha256(binary), cpu_pair=options.cpu_pair,
                    coordinator_allowed_cpus=sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else None,
                    load_before=common.describe(["uptime"]))
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in attempts:
        directory = output / f"attempt-{request['attempt']:04d}"
        directory.mkdir()
        failure = None
        try:
            execute(binary, request, cases[request["case"]], directory, options.timeout, options.start_lead_ms, options.cpu_pair)
            report = validate_attempt(directory, request, cases[request["case"]], snapshot["version"])
            write_json(directory / "report.json", report)
            reports.append(report)
            with (output / "reports.jsonl").open("a") as stream:
                stream.write(json.dumps(report, sort_keys=True, allow_nan=False) + "\n")
        except BaseException as error:
            failure = str(error)
            write_json(directory / "failure.json", dict(request=request, error=failure))
            manifest["failures"].append(dict(request=request, error=failure))
        finally:
            path, digest = source.archive_attempt(directory, output, request["attempt"])
            manifest["raw_sha256"][path] = digest
            write_json(output / "manifest.json", manifest)
        print(json.dumps(dict(attempt=request, status="failed" if failure else "passed", error=failure)), flush=True)
        if failure:
            break
    manifest["source_after"] = frozen_source(options.source_commit)
    manifest["executable_sha256_after"] = sha256(binary)
    manifest["complete"] = not manifest["failures"] and len(reports) == len(attempts)
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)
    require(manifest["complete"], "Collection failed; every attempted record is retained")
    checked, reconstructed = reconstruct(output)
    summarize(output, checked, reconstructed)


def reconstruct(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["format"] == "angaria-loss-study-v1" and manifest["complete"] and not manifest["failures"], "Incomplete/failed collection")
    require(manifest["source"] == manifest["source_after"] and manifest["executable_sha256_before"] ==
            manifest["executable_sha256_after"] == manifest["build"]["sha256"]["executable"], "Source/executable changed")
    require(manifest["dependency"] == ipc.pinned_dependency(), "Nanomsg dependency pin changed")
    cases, attempts = plan(**manifest["plan_options"])
    require(cases == manifest["cases"] and attempts == manifest["attempts"], "Frozen plan differs")
    stored = [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()]
    require(len(stored) == len(attempts) == len(manifest["raw_sha256"]), "Missing/extra attempt population")
    for name, digest in manifest["build"]["sha256"].items():
        if name not in ("angaria.a", "nanomsg.a", "executable"):
            require(name == Path(name).name and sha256(output / "provenance" / name) == digest, "Build evidence changed")
    reports = []
    for request, expected in zip(attempts, stored):
        path = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(sha256(output / path) == manifest["raw_sha256"].get(path), "Raw attempt checksum changed/missing")
        with tempfile.TemporaryDirectory(prefix="aloss-verify-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(output / path, directory)
            report = validate_attempt(directory, request, cases[request["case"]], manifest["source"]["version"])
            affinity = load_json((directory / "affinity.json").read_text())
            require(affinity["requested"] == manifest["cpu_pair"], "Attempt CPU placement differs from frozen cohort")
            require(report == expected and report == load_json((directory / "report.json").read_text()), "Derived report differs from raw reconstruction")
            reports.append(report)
    return manifest, reports


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="operation", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("binary", type=Path)
    collection.add_argument("--source-commit", required=True)
    collection.add_argument("--output", type=Path, required=True)
    collection.add_argument("--host-label", required=True)
    collection.add_argument("--inputs", type=lambda text: [int(part) for part in text.split(",")], default=[1, 2])
    collection.add_argument("--delays", type=lambda text: [int(part) for part in text.split(",")], default=[0, 50])
    collection.add_argument("--profiles", type=lambda text: text.split(","), default=list(PROFILES))
    collection.add_argument("--cpu-pair", type=lambda text: [int(part) for part in text.split(",")],
                            help="Linux-only producer,consumer CPUs; observed placement is retained and checked")
    for name, default in (("rotations", 3), ("messages", 4096), ("warmup", 256), ("payload-bytes", 64),
                          ("ring-slots", 64), ("budget-ms", 60000), ("timeout", 120), ("start-lead-ms", 100)):
        collection.add_argument("--" + name, type=int, default=default)
    for action in ("verify", "summarize"):
        commands.add_parser(action).add_argument("output", type=Path)
    options = parser.parse_args()
    if options.operation == "collect":
        collect(options)
    else:
        output = options.output.resolve(strict=True)
        manifest, reports = reconstruct(output)
        if options.operation == "summarize":
            summarize(output, manifest, reports)
        print(json.dumps(dict(verified_attempts=len(reports), source=manifest["source"]["commit"])))


if __name__ == "__main__":
    main()
