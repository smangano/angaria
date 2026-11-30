#!/usr/bin/env python3
"""Check the matched-input adapter's real process wiring and output barrier.

This is a small functional check, not a performance campaign. It reuses the
loss collector's independent FIFO/payload/ACK reconstruction, then checks the
new separate nanomsg connections and the common FINISH fence explicitly.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time
from unittest import mock

sys.dont_write_bytecode = True
ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "benchmarks"))
import loss_study as study


def check_ready(directory, profile, inputs, topology):
    for role in ("producer", "consumer"):
        transcript = [study.load_json(line) for line in
                      (directory / (role + ".stdout.txt")).read_text().splitlines()]
        ready = transcript[0]
        study.require(ready["event"] == "READY" and type(ready.get("logical_inputs")) is int and
                      ready["logical_inputs"] == inputs,
                      "READY did not identify every logical input")
        if profile == "nanomsg":
            connections = inputs if topology == "separate" else 1
            expected = dict(nanomsg_topology=topology, nanomsg_push_sockets=connections,
                            nanomsg_pull_sockets=1, nanomsg_connections=connections,
                            nanomsg_buffer_bytes=131072)
            study.require(all(type(ready.get(key)) is type(value) and ready[key] == value
                              for key, value in expected.items()),
                          "READY socket/connection topology differs from the requested control")


def run_attempt(binary, directory, request, case, version):
    original_send = study.source.Workers.send
    fence_checks = []

    def guarded_send(workers, names, message):
        if message == "FINISH":
            # Hold the release barrier briefly, giving an incorrectly eager
            # worker a chance to expose sidecar I/O before either peer is
            # released. This is protocol qualification, not a speed threshold.
            records = [study.load_json(line) for line in
                       (workers.directory / "control.jsonl").read_text().splitlines()]
            completed = {item["worker"] for item in records if item["kind"] == "event" and
                         item["value"]["event"] == "DONE"}
            study.require(completed == {"producer", "consumer"},
                          "FINISH was released before both actors reported DONE")
            time.sleep(0.02)
            for role in ("producer", "consumer"):
                study.require(not (workers.directory / (role + ".bin")).exists(),
                              role + " wrote its sidecar before the common FINISH barrier")
                study.require(workers.workers[role]["process"].poll() is None,
                              role + " exited before FINISH")
            fence_checks.append(workers.directory)
        return original_send(workers, names, message)

    # The hook is confined to this test process; benchmark collection keeps its
    # original coordinator. It observes the last instant before FINISH is sent.
    with mock.patch.object(study.source.Workers, "send", guarded_send):
        study.execute(binary, request, case, directory, timeout=20, lead_ms=5)
    study.require(fence_checks == [directory], "Expected one observed common FINISH release")
    report = study.validate_attempt(directory, request, case, version)
    study.require((report["accepted"], report["delivered"], report["lost"]) == (128, 128, 0),
                  "The fixed measured population was not delivered exactly")
    required = request["profile"].endswith("-required")
    study.require(len(report["per_input"]) == case["inputs"] and
                  all(row["delivered"] == case["messages"] and row["lost"] == 0 and
                      (row["completion_latency"] is not None) == required for row in report["per_input"]),
                  "Per-input coverage or processing acknowledgment mode differs")
    check_ready(directory, request["profile"], case["inputs"], case.get("nanomsg_topology", "multiplexed"))
    return dict(request, inputs=case["inputs"], accepted=report["accepted"],
                delivered=report["delivered"], lost=report["lost"], finish_fence_checked=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path)
    parser.add_argument("--output", type=Path, help="retain all test evidence in a new directory")
    options = parser.parse_args()
    binary = options.executable.resolve()
    study.require(binary.is_file(), "Missing comparison executable: " + str(binary))
    output = options.output.resolve() if options.output else Path(tempfile.mkdtemp(prefix="angaria-matched-input-smoke-"))
    if options.output:
        output.mkdir(parents=True, exist_ok=False)
    succeeded = False
    try:
        version = (ROOT / "VERSION").read_text().strip()
        results = []
        cells = [(inputs, profile, "separate") for inputs in (1, 2)
                 for profile in ("recover-none", "recover-required", "nanomsg")]
        # Preserve the historical default as an explicit control: two logical
        # inputs still share one nanomsg pipe when the new flag is omitted.
        cells.append((2, "nanomsg", "multiplexed"))
        for number, (inputs, profile, topology) in enumerate(cells, 1):
            directory = output / ("attempt-%02d" % number)
            directory.mkdir()
            request = dict(attempt=number, case="functional-smoke", profile=profile, rotation=1, position=number)
            # Keep TOTAL workload constant; these collector settings are per input.
            case = dict(inputs=inputs, messages=128 // inputs, warmup=16 // inputs,
                        payload_bytes=64, ring_slots=64, consumer_delay_ms=0, budget_ms=10000)
            if topology == "separate":
                case["nanomsg_topology"] = topology
            results.append(run_attempt(binary, directory, request, case, version))
        study.write_json(output / "results.json", results)
        print("Validated 7 process pairs: fixed input counts, FIFO/payload/ACK coverage, separate IPC connections and FINISH output fence.")
        succeeded = True
        return 0
    except (OSError, ValueError, subprocess.TimeoutExpired) as error:
        print("matched_input_smoke: " + str(error), file=sys.stderr)
        return 1
    finally:
        if succeeded and not options.output:
            shutil.rmtree(output)
        else:
            print("Retained matched-input smoke evidence: " + str(output), file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
