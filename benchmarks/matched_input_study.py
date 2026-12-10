#!/usr/bin/env python3
"""Reconstruct fixed-total, separately connected 1/2-input IPC comparisons.

The topology and message populations are fixed rather than inferred from a
plot label. Reuse the historical adapter/control protocol without changing its
default multiplexed mode or the reconstruction of earlier loss studies.
"""
import argparse
from array import array
from datetime import datetime, timezone
import hashlib
import json
import mmap
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import sys
import tarfile
import tempfile

sys.dont_write_bytecode = True
import loss_study as loss
import run_ipc_comparison as ipc

ROOT = Path(__file__).resolve().parents[1]
TOTAL_MESSAGES, TOTAL_WARMUP = 1048576, 8192
PROFILES = ("recover-none", "recover-required", "nanomsg")
PLAN_OPTIONS = dict(total_messages=TOTAL_MESSAGES, total_warmup=TOTAL_WARMUP,
                    inputs=[1, 2], rotations=6, profiles=list(PROFILES),
                    payload_bytes=64, ring_slots=64, budget_ms=60000)
require, load_json, write_json, sha256 = loss.require, loss.load_json, loss.write_json, loss.sha256


def plan(total_messages=TOTAL_MESSAGES, total_warmup=TOTAL_WARMUP, inputs=(1, 2),
         rotations=6, profiles=PROFILES, payload_bytes=64, ring_slots=64, budget_ms=60000):
    require(type(total_messages) is int and total_messages == TOTAL_MESSAGES and
            type(total_warmup) is int and total_warmup == TOTAL_WARMUP,
            "Matched study requires the fixed measured/warmup totals")
    require(isinstance(inputs, (list, tuple)) and tuple(inputs) == (1, 2) and all(type(value) is int for value in inputs),
            "Matched inputs must be 1 and 2")
    require(type(rotations) is int and rotations == 6 and isinstance(profiles, (list, tuple)) and tuple(profiles) == PROFILES,
            "Matched study requires six cyclic rotations of all three profiles")
    require(type(payload_bytes) is int and payload_bytes == 64 and type(ring_slots) is int and ring_slots == 64 and
            type(budget_ms) is int and budget_ms == 60000, "Matched payload/window/budget changed")
    cases = {f"separate-n{count}-total{total_messages}-p64-k64":
             dict(inputs=count, messages=total_messages // count, warmup=total_warmup // count,
                  payload_bytes=payload_bytes, ring_slots=ring_slots, consumer_delay_ms=0,
                  budget_ms=budget_ms, nanomsg_topology="separate") for count in inputs}
    attempts, names = [], list(cases)
    for rotation in range(rotations):
        # Both source count and profile position are balanced. Each profile
        # occupies each position twice for each input count.
        ordered_cases = names[rotation % 2:] + names[:rotation % 2]
        offset = rotation % len(profiles)
        ordered_profiles = profiles[offset:] + profiles[:offset]
        for case_position, name in enumerate(ordered_cases, 1):
            for position, profile in enumerate(ordered_profiles, 1):
                attempts.append(dict(attempt=len(attempts) + 1, case=name, profile=profile,
                                     rotation=rotation + 1, position=position, case_position=case_position))
    return cases, attempts


class MappedRows:
    """Read fixed-size sidecars without retaining a million Python tuples."""
    def __init__(self, path):
        self.path, self.file, self.mapping, self.count = path, None, None, 0

    def __enter__(self):
        self.file = self.path.open("rb")
        try:
            size = self.path.stat().st_size
            require(size >= 16, "Truncated matched sidecar")
            self.mapping = mmap.mmap(self.file.fileno(), 0, access=mmap.ACCESS_READ)
            require(self.mapping[:8] == b"ANGLOSS1", "Wrong matched sidecar header")
            self.count = int.from_bytes(self.mapping[8:16], "little")
            require(size == 16 + self.count * loss.ROW.size, "Truncated or extended matched sidecar")
            return self
        except BaseException:
            self.__exit__(None, None, None)
            raise

    def __exit__(self, *_):
        if self.mapping is not None:
            self.mapping.close()
        if self.file is not None:
            self.file.close()

    def __len__(self):
        return self.count

    def __getitem__(self, index):
        require(type(index) is int and 0 <= index < self.count, "Matched row index is outside its sidecar")
        return loss.ROW.unpack_from(self.mapping, 16 + index * loss.ROW.size)

    def __iter__(self):
        for index in range(self.count):
            yield self[index]


def named_command(argv):
    require(type(argv) is list and argv and all(type(item) is str for item in argv), "Invalid original actor command")
    prefix = None
    if argv[0] == "taskset":
        require(len(argv) > 3 and argv[1] == "--cpu-list", "Unexpected actor placement prefix")
        prefix, argv = argv[2], argv[3:]
    require(len(argv) % 2 == 1, "Actor command has incomplete named arguments")
    options = {}
    for name, value in zip(argv[1::2], argv[2::2]):
        require(name.startswith("--") and name not in options, "Duplicate or invalid actor option")
        options[name] = value
    return argv[0], prefix, options


def validate_topology(directory, request, case, binary=None):
    control = [load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    starts = {item["worker"]: item for item in control if item["kind"] == "start"}
    affinity = load_json((directory / "affinity.json").read_text())
    directories, executables, output_parents = set(), set(), set()
    for role in ("setup", "producer", "consumer"):
        command_file = "setup.command.json" if role == "setup" else role + ".command.json"
        recorded = load_json((directory / command_file).read_text())
        require(recorded == starts[role]["argv"], "Original actor command differs from executed command")
        executable, prefix, arguments = named_command(recorded)
        executables.add(executable)
        if binary is not None:
            require(executable == str(binary), "Actor executable differs from frozen build")
        expected = {"--role": role, "--profile": request["profile"],
                    **{"--" + name.replace("_", "-"): str(value) for name, value in case.items()}}
        require("--directory" in arguments, "Actor omitted the Session directory")
        directories.add(arguments["--directory"])
        expected["--directory"] = arguments["--directory"]
        if role == "setup":
            require(prefix is None, "Setup unexpectedly uses an actor CPU prefix")
        else:
            require("--output" in arguments and Path(arguments["--output"]).name == role + ".bin",
                    "Actor sidecar identity differs")
            output_parents.add(str(Path(arguments["--output"]).parent))
            expected["--output"] = arguments["--output"]
            cpu = None if affinity["requested"] is None else affinity["requested"][0 if role == "producer" else 1]
            require(prefix == (None if cpu is None else str(cpu)), "Actor CPU prefix differs from requested placement")
            ready = next(item["value"] for item in control if item["kind"] == "event" and
                         item["worker"] == role and item["value"]["event"] == "READY")
            require(type(ready.get("logical_inputs")) is int and ready["logical_inputs"] == case["inputs"],
                    "READY logical input count differs from the fixed workload")
            if request["profile"] == "nanomsg":
                topology = dict(nanomsg_topology="separate", nanomsg_push_sockets=case["inputs"],
                                nanomsg_pull_sockets=1, nanomsg_connections=case["inputs"], nanomsg_buffer_bytes=131072)
                require(all(type(ready.get(name)) is type(value) and ready[name] == value
                            for name, value in topology.items()), "READY does not prove the separate nanomsg topology")
        require(arguments == expected, "Actor profile/workload/topology arguments differ from the frozen case")
    require(len(directories) == len(executables) == len(output_parents) == 1,
            "Actors did not share the same benchmark/Session/sidecar context")


def validate_attempt(directory, request, case, version, binary=None):
    require(request["profile"] in PROFILES and case.get("nanomsg_topology") == "separate" and
            all(type(case.get(name)) is int for name in ("inputs", "messages", "warmup", "payload_bytes",
                                                        "ring_slots", "consumer_delay_ms", "budget_ms")) and
            case["inputs"] in (1, 2) and 1 <= case["messages"] <= TOTAL_MESSAGES and
            0 <= case["warmup"] <= TOTAL_WARMUP and case["payload_bytes"] == 64 and
            case["ring_slots"] == 64 and case["budget_ms"] == 60000 and case["consumer_delay_ms"] == 0,
            "Not a separately connected, reliable matched-input case")
    return validate_reliable_attempt(directory, request, case, version, binary)


def validate_reliable_attempt(directory, request, case, version, binary=None, payload_lengths=None):
    """Check every accepted and delivered row for a reliable workload."""
    done = loss.authenticated_done(directory, version)
    require(set(done) == {"producer", "consumer"}, "Unexpected matched actor population")
    validate_topology(directory, request, case, binary)
    inputs, warmup, measured = case["inputs"], case["warmup"], case["messages"]
    final, required = warmup + measured, request["profile"].endswith("-required")
    latencies = [array("Q") for _ in range(inputs)]
    completions = [array("Q") for _ in range(inputs)] if required else None
    by_length = None if payload_lengths is None else {length: array("Q") for length in payload_lengths}
    completion_by_length = None if by_length is None or not required else {
        length: array("Q") for length in payload_lengths}
    with MappedRows(directory / "producer.bin") as accepted, MappedRows(directory / "consumer.bin") as received:
        require(len(accepted) == len(received) == final * inputs, "Missing/extra accepted or delivered matched population")
        previous_end, incarnation = 0, None
        for index, row in enumerate(accepted):
            kind, input_id, first, last, start, end, ack, publication, actor, digest, _, reserved = row
            sequence, expected_input = index // inputs + 1, index % inputs
            require(kind == 2 and input_id == expected_input and first == last == sequence and
                    0 < start <= end <= done["producer"]["end_ns"] and start >= previous_end and
                    ack == reserved == 0 and actor > 0, "Invalid accepted row/order/clock in matched workload")
            previous_end = end
            if incarnation is None:
                incarnation = actor
            require(actor == incarnation and publication == (sequence if request["profile"] == "nanomsg" else index + 1),
                    "Accepted publication identity differs from the ordered producer")
            if request["profile"] == "nanomsg":
                require(actor == 1, "Synthetic nanomsg incarnation changed")
            require(digest == loss.expected_payload_hash(case, input_id, sequence, start),
                    "Accepted payload hash differs from independently constructed exact bytes")
            if sequence <= warmup:
                require(end <= done["producer"]["t0_ns"], "Warmup acceptance crosses measured barrier")
            else:
                require(start >= done["producer"]["active_start_ns"], "Measured acceptance precedes active producer")
        next_sequence, ordinals = [1] * inputs, [1, 1]
        previous_completed, measured_started, warmup_received = 0, False, 0
        for row in received:
            kind, input_id, first, last, start, observed, ack, publication, actor, digest, ordinal, _ = row
            require(kind == 0 and input_id < inputs and first == last == next_sequence[input_id] and first <= final,
                    "Gap, missing, duplicate or reordered matched delivery")
            next_sequence[input_id] += 1
            producer = accepted[(first - 1) * inputs + input_id]
            require((start, publication, actor, digest) == (producer[4], producer[7], producer[8], producer[9]),
                    "Delivered identity/payload differs from its exact accepted row")
            require(0 < start <= observed <= done["consumer"]["end_ns"] and observed >= previous_completed,
                    "Matched receive clock overlaps prior completion or exceeds its actor")
            require((observed <= ack <= done["consumer"]["end_ns"]) if required else ack == 0,
                    "Matched acknowledgment timestamp/mode differs")
            previous_completed = ack if required else observed
            stage = int(first > warmup)
            require(ordinal == ordinals[stage], "Matched result ordinal skipped or duplicated")
            ordinals[stage] += 1
            if stage:
                measured_started = True
                require(warmup_received == warmup * inputs and observed >= done["consumer"]["active_start_ns"],
                        "Measured delivery precedes complete warmup or active consumer")
                latencies[input_id].append(observed - start)
                if required:
                    completions[input_id].append(ack - start)
                if by_length is not None:
                    width = payload_lengths[(first - 1) % len(payload_lengths)]
                    by_length[width].append(observed - start)
                    if completion_by_length is not None:
                        completion_by_length[width].append(ack - start)
            else:
                require(not measured_started and previous_completed <= done["consumer"]["t0_ns"],
                        "Warmup delivery crosses measured barrier")
                warmup_received += 1
        require(next_sequence == [final + 1] * inputs, "Matched per-input delivered coverage is incomplete")
    first_active = min(done[role]["active_start_ns"] for role in ("producer", "consumer"))
    last_complete = max(done[role]["end_ns"] for role in ("producer", "consumer"))
    pair_ns = last_complete - first_active
    consumer_ns = done["consumer"]["end_ns"] - first_active
    producer_active = done["producer"]["end_ns"] - done["producer"]["active_start_ns"]
    consumer_active = done["consumer"]["end_ns"] - done["consumer"]["active_start_ns"]
    per_input = [dict(input=index, delivered=measured, lost=0,
                      delivery_latency=loss.loss_quantiles(latencies[index]),
                      completion_latency=loss.loss_quantiles(completions[index]) if required else None)
                 for index in range(inputs)]
    require(all(item["delivery_latency"]["count"] == measured for item in per_input), "Matched latency population differs")
    total = measured * inputs
    result = dict(request=request, accepted=total, delivered=total, lost=0, nanomsg_topology="separate",
                pair_delivered_per_second=total * 1e9 / pair_ns, pair_interval_ns=pair_ns,
                consumer_completed_per_second=total * 1e9 / consumer_ns, consumer_completion_interval_ns=consumer_ns,
                producer_accepted_per_second=total * 1e9 / producer_active, producer_active_ns=producer_active,
                consumer_active_ns=consumer_active,
                actor_start_skew_ns=done["consumer"]["active_start_ns"] - done["producer"]["active_start_ns"],
                producer_cpu_ns=done["producer"]["cpu_ns"], consumer_cpu_ns=done["consumer"]["cpu_ns"], per_input=per_input,
                completion_semantics="Every delivered payload was verified and its processing ACK returned" if required else
                    "Every delivered payload was verified; no processing ACK is provided")
    if by_length is not None:
        result["per_length"] = {str(length): dict(delivery_latency=loss.loss_quantiles(samples),
            completion_latency=loss.loss_quantiles(completion_by_length[length]) if required else None)
            for length, samples in by_length.items()}
    return result


def frozen_source(commit):
    result = loss.frozen_source(commit)
    name = "benchmarks/matched_input_study.py"
    require((ROOT / name).read_bytes() == subprocess.check_output(["git", "show", commit + ":" + name], cwd=ROOT),
            "Unfrozen matched-input collector")
    result["sha256"][name] = sha256(ROOT / name)
    return result


def summarize(output, manifest, reports):
    rows = []
    for case in manifest["cases"]:
        for profile in PROFILES:
            population = [report for report in reports if report["request"]["case"] == case and report["request"]["profile"] == profile]
            require(len(population) == 6, "Matched summary requires all six rotations")
            row = dict(case=case, profile=profile, attempts=len(population), per_input=[])
            for metric in ("pair_delivered_per_second", "pair_interval_ns", "consumer_completed_per_second",
                           "producer_accepted_per_second", "consumer_active_ns", "actor_start_skew_ns",
                           "producer_cpu_ns", "consumer_cpu_ns"):
                values = [item[metric] for item in population]
                row[metric] = dict(median=statistics.median(values), minimum=min(values), maximum=max(values), values=values)
            for input_id in range(manifest["cases"][case]["inputs"]):
                values = [item["per_input"][input_id] for item in population]
                row["per_input"].append(dict(input=input_id, latency_samples=[item["delivery_latency"]["count"] for item in values],
                    delivery_latency={name: [item["delivery_latency"][name] for item in values]
                                      for name in ("p50_ns", "p99_ns", "maximum_ns")},
                    completion_latency={name: [item["completion_latency"][name] for item in values]
                                        for name in ("p50_ns", "p99_ns", "maximum_ns")} if profile.endswith("-required") else None))
            rows.append(row)
    result = dict(format="angaria-matched-input-summary-v1", source=manifest["source"]["commit"],
                  host_label=manifest["host_label"], rows=rows,
                  interpretation="Fixed total delivered workload; one PUSH and distinct IPC connection per logical input, one PULL. Pair rate spans first actor activity through both actors' completion. Nanomsg is unrecorded/unacknowledged and has different buffering.")
    write_json(output / "summary.json", result)
    return result


def hash_stream(stream):
    digest = hashlib.sha256()
    for chunk in iter(lambda: stream.read(1024 * 1024), b""):
        digest.update(chunk)
    return digest.hexdigest()


def archive_verified_attempt(directory, output, number):
    require(not (output / "raw" / f"attempt-{number:04d}.tar.gz").exists(), "Original matched archive already exists")
    path, digest = loss.source.archive_attempt(directory, output, number)
    originals = {item.name: item for item in directory.iterdir()}
    with tarfile.open(output / path) as archive:
        members = archive.getmembers()
        require({item.name for item in members} == set(originals), "Compressed attempt omitted or added evidence")
        for member in members:
            require(member.isfile() and member.size == originals[member.name].stat().st_size,
                    "Compressed attempt member differs")
            with originals[member.name].open("rb") as original:
                require(hash_stream(original) == hash_stream(archive.extractfile(member)),
                        "Compressed attempt content differs from original")
    # Compression preserves every original byte. Remove only the verified
    # uncompressed duplicate, keeping local disk bounded to one raw trial.
    shutil.rmtree(directory)
    return path, digest


def require_frozen_identity(manifest):
    require(manifest["source"] == manifest["source_after"] and manifest["executable_sha256_before"] ==
            manifest["executable_sha256_after"] == manifest["build"]["sha256"]["executable"], "Source/executable changed")


def collect(options):
    binary, output = options.binary.resolve(strict=True), options.output.resolve()
    require(not output.exists(), "Choose a new output; original evidence is never overwritten")
    require(1 <= options.timeout <= 120 and 1 <= options.start_lead_ms <= 1000, "Invalid matched timing bounds")
    if options.cpu_pair:
        require(sys.platform.startswith("linux") and len(options.cpu_pair) == 2 and len(set(options.cpu_pair)) == 2 and
                all(type(cpu) is int and cpu >= 0 for cpu in options.cpu_pair), "CPU pair requires two distinct Linux CPUs")
    snapshot = frozen_source(options.source_commit)
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    _, build = loss.provenance.build_snapshot(binary, output)
    for name in ("flags.make", "link.txt"):
        original = binary.parent / "CMakeFiles/angaria_loss_comparison.dir" / name
        require(original.is_file(), "Missing matched adapter build provenance")
        destination = output / "provenance" / ("angaria_loss_comparison-" + name)
        shutil.copyfile(original, destination)
        build["sha256"][destination.name] = sha256(destination)
    cases, attempts = plan()
    manifest = dict(format="angaria-matched-input-study-v1", complete=False, source=snapshot, build=build,
                    binary=str(binary), dependency=loss.ipc.pinned_dependency(), host_label=options.host_label,
                    plan_options=PLAN_OPTIONS, cases=cases, attempts=attempts, raw_sha256={}, failures=[],
                    started_utc=datetime.now(timezone.utc).isoformat(), command=sys.argv, cpu_pair=options.cpu_pair,
                    executable_sha256_before=sha256(binary),
                    coordinator_allowed_cpus=sorted(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else None,
                    load_before=loss.common.describe(["uptime"]))
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in attempts:
        directory = output / f"attempt-{request['attempt']:04d}"
        directory.mkdir()
        failure = None
        try:
            loss.execute(binary, request, cases[request["case"]], directory, options.timeout, options.start_lead_ms, options.cpu_pair)
            report = validate_attempt(directory, request, cases[request["case"]], snapshot["version"], binary)
            write_json(directory / "report.json", report)
            reports.append(report)
            with (output / "reports.jsonl").open("a") as stream:
                stream.write(json.dumps(report, sort_keys=True, allow_nan=False) + "\n")
        except BaseException as error:
            failure = str(error)
            write_json(directory / "failure.json", dict(request=request, error=failure))
            manifest["failures"].append(dict(request=request, error=failure))
        finally:
            path, digest = archive_verified_attempt(directory, output, request["attempt"])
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
    require(manifest["complete"], "Matched collection failed; every attempted record is retained")
    require(len(reports) == len(attempts) == len(manifest["raw_sha256"]), "Missing/extra matched attempt population")
    require_frozen_identity(manifest)
    # Each report was validated against its original sidecars, and compression
    # compared every retained byte before removing those originals. Avoid a
    # second million-row payload pass here; standalone verify and plot generation
    # still reconstruct all archived raw evidence, including after archive copy.
    summarize(output, manifest, reports)


def reconstruct(output):
    manifest = load_json((output / "manifest.json").read_text())
    require(manifest["format"] == "angaria-matched-input-study-v1" and manifest["complete"] is True and
            not manifest["failures"], "Incomplete/failed matched collection")
    require_frozen_identity(manifest)
    require(manifest["dependency"] == loss.ipc.pinned_dependency(), "Nanomsg pin differs")
    cases, attempts = plan(**manifest["plan_options"])
    require(cases == manifest["cases"] and attempts == manifest["attempts"], "Frozen matched plan differs")
    stored = [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()]
    require(len(stored) == len(attempts) == len(manifest["raw_sha256"]), "Missing/extra matched attempt population")
    for name, digest in manifest["build"]["sha256"].items():
        if name not in ipc.BINARY_BUILD_INPUTS:
            require(name == Path(name).name and sha256(output / "provenance" / name) == digest, "Build evidence changed")
    reports = []
    for request, expected in zip(attempts, stored):
        path = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        require(sha256(output / path) == manifest["raw_sha256"].get(path), "Raw matched archive checksum changed/missing")
        with tempfile.TemporaryDirectory(prefix="amatched-verify-") as temporary:
            directory = Path(temporary)
            loss.source.extract_attempt(output / path, directory)
            report = validate_attempt(directory, request, cases[request["case"]], manifest["source"]["version"], manifest["binary"])
            affinity = load_json((directory / "affinity.json").read_text())
            require(affinity["requested"] == manifest["cpu_pair"], "Retained CPU placement differs from matched cohort")
            require(report == expected == load_json((directory / "report.json").read_text()), "Matched report differs from original raw reconstruction")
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
    collection.add_argument("--cpu-pair", type=lambda text: [int(part) for part in text.split(",")])
    collection.add_argument("--timeout", type=int, default=120)
    collection.add_argument("--start-lead-ms", type=int, default=100)
    for operation in ("verify", "summarize"):
        commands.add_parser(operation).add_argument("output", type=Path)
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
