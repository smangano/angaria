#!/usr/bin/env python3
"""Collect and verify paired order retention and ephemeral pressure attempts."""

import argparse
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
from time import monotonic_ns

SHARED = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification")
sys.path.insert(0, str(SHARED))
from verify_qualification import PLAN, composed_attempt, distribution, paired_percent, require


def write_json(path, value):
    with path.open("x", encoding="utf-8") as stream:
        json.dump(value, stream, indent=2, sort_keys=True, allow_nan=False)
        stream.write("\n")


def execute(executable, lane, attempt):
    command = [str(executable), lane, str(attempt / "samples"), "4096"]
    with (attempt / "stdout.log").open("xb") as stdout, (attempt / "stderr.log").open("xb") as stderr:
        started = monotonic_ns()
        with subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                              start_new_session=True) as process:
            try:
                process.wait(timeout=60)
            finally:
                if process.poll() is None:
                    os.killpg(process.pid, signal.SIGKILL)
                    process.wait()
                write_json(attempt / "process.json", {
                    "command": command, "started_ns": started, "finished_ns": monotonic_ns(),
                    "returncode": process.returncode,
                })
    require(process.returncode == 0, f"{attempt}: benchmark failed; see stderr.log")


def collect(executable, output):
    output.mkdir()
    identity = hashlib.sha256(executable.read_bytes()).hexdigest()
    write_json(output / "plan.json", {"lanes": PLAN, "executable": str(executable), "sha256": identity})
    for i, lane in enumerate(PLAN, 1):
        attempt = output / f"{i:02d}-{lane}"
        attempt.mkdir()
        print(f"Running {attempt.name}", flush=True)
        execute(executable, lane, attempt)
    require(hashlib.sha256(executable.read_bytes()).hexdigest() == identity, "Benchmark executable changed")


def verify(output):
    plan = json.loads((output / "plan.json").read_text())
    require(tuple(plan["lanes"]) == PLAN, "Composed benchmark plan changed")
    expected = [(f"{i:02d}-{lane}", lane) for i, lane in enumerate(PLAN, 1)]
    require({path.name for path in output.iterdir() if path.is_dir()} == {tag for tag, _ in expected},
            "Composed attempt directory roster changed")
    runs = {"control": [], "pressure": []}
    last = 0
    for tag, lane in expected:
        attempt = output / tag
        process = json.loads((attempt / "process.json").read_text())
        executable, observed_lane, samples, count = process["command"]
        require(executable == plan["executable"] and observed_lane == lane and count == "4096" and
                Path(samples).parts[-3:] == (output.name, tag, "samples") and
                process["returncode"] == 0 and last <= process["started_ns"] < process["finished_ns"],
                f"{attempt}: inconsistent command, process outcome or attempt order")
        last = process["finished_ns"]
        require((attempt / "stdout.log").read_text().splitlines() ==
                [f"{lane} verified 16384 fresh orders and retained replay"] and
                (attempt / "stderr.log").read_bytes() == b"", f"{attempt}: unexpected command output")
        runs[lane].append(composed_attempt(attempt / "samples", lane))
    summaries = {lane: {key: distribution([attempt[key] for attempt in attempts]) for key in attempts[0]}
                 for lane, attempts in runs.items()}
    changes = {metric: paired_percent(summaries["control"][metric]["attempt_values"],
                                     summaries["pressure"][metric]["attempt_values"])
               for metric in ("completed_per_second", "delivery_p99_ns", "scheduled_delivery_p99_ns")}
    return {"composed": summaries, "composed_paired_change_percent": changes, "verified_attempts": len(PLAN)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collection = commands.add_parser("collect")
    collection.add_argument("executable", type=Path)
    collection.add_argument("output", type=Path)
    replay = commands.add_parser("verify")
    replay.add_argument("output", type=Path)
    replay.add_argument("summary", type=Path)
    args = parser.parse_args()
    output = args.output.resolve()
    if args.action == "collect":
        collect(args.executable.resolve(strict=True), output)
        write_json(output / "summary.json", verify(output))
    else:
        write_json(args.summary, verify(output))


if __name__ == "__main__":
    main()
