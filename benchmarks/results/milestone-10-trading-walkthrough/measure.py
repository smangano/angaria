"""Measure and reconstruct the whole original and release walkthroughs."""

import argparse
import hashlib
import json
from math import ceil
import os
from pathlib import Path
import shutil
import signal
from statistics import median
import subprocess
import sys
import tempfile
import time


ROOT = Path(__file__).resolve().parents[3]
PRIMER = ROOT / "examples/primer"
LANES = ("baseline", "release")
DEFAULT_PAIRS = 20
TIMEOUT_SECONDS = 120
FORMAT = "angaria-m10-trading-walkthrough-v1"
COMMON_REPORT = "Verified 16 quotes, 3 orders, 2 executions, and 8 unique audit effects."
RELEASE_REPORTS = (
    "Verified recorded orders completed while the ephemeral feed stayed full.",
    "CAPACITY ALERT Strategy committed_records=3 reserved_records=4 remaining_records=1",
    "Verified graceful shutdown of five roles, including a cancelled Audit receive.",
    "Verified replay of 3 accepted orders with original publication identities and no ephemeral history.",
)
POLICY_REPORT = "Policies: all_destinations, recover_from_log quotes, strict selection."
AUDIT_LINES = (
    "Order 1 101", "Decision 1 1", "Execution 1 101",
    "Order 2 102", "Decision 2 1", "Execution 2 102",
    "Order 3 103", "Decision 3 0",
)
ROLE_LOGS = (
    "setup.log", "MarketData-1.log", "MarketData-2.log", "Strategy-1.log",
    "Risk-1.log", "Exchange-1.log", "Audit-1.log", "Audit-2.log",
)


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(file):
    with file.open("rb") as stream:
        result = hashlib.sha256()
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def write_json(file, data):
    file.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n", encoding="utf-8")


def attempt_plan(pairs):
    for pair in range(pairs + 1):
        for lane in (LANES if pair % 2 == 0 else LANES[::-1]):
            yield pair, lane, f"{pair:02d}-{lane}"


def preserve_workspace(workspace, output):
    if not workspace.is_dir():
        return
    output.mkdir()
    for name in ("settings.toml", "audit-trace.txt"):
        source = workspace / name
        if source.is_file():
            shutil.copyfile(source, output / name)
    logs = workspace / "logs"
    if logs.is_dir():
        shutil.copytree(logs, output / logs.name)


def read_fields(file, kind):
    lines = file.read_text(encoding="utf-8").splitlines()
    rows = [line for line in lines if line.startswith(kind + "\t")]
    require(len(rows) == 1, f"{file} does not have one {kind} row")
    return dict(part.split("=", 1) for part in rows[0].split("\t")[1:])


def validate_operator_logs(logs):
    for label, returned in (
        ("telemetry-full-before-orders", 0), ("telemetry-full-after-orders", 0),
        ("telemetry-borrowed", 0), ("telemetry-returned", 1),
    ):
        file = logs / f"{label}.stdout"
        pressure = read_fields(file, "QUEUE_PRESSURE")
        expected = {
            "delivery": "ephemeral", "ring_capacity": "1", "accepted_sequence": "1",
            "returned_sequence": str(returned), "unreturned": str(1 - returned), "available_credits": str(returned),
        }
        require(all(pressure.get(key) == value for key, value in expected.items()), f"{file} has incorrect pressure")

    file = logs / "strategy-capacity.stdout"
    capacity = read_fields(file, "PRODUCER_STATUS")
    require(tuple(capacity.get(key) for key in ("used_records", "reserved_records", "remaining_records")) ==
            ("3", "4", "1"), f"{file} has an incorrect capacity alert")
    require(0 < int(capacity["used_bytes"]) < int(capacity["reserved_bytes"]), f"{file} has no remaining byte budget")

    for filename, expected in (
        ("Audit-2.log", "SHUTDOWN Audit CANCELLED"), ("MarketData-2.log", "SHUTDOWN MarketData"),
        ("Strategy-1.log", "SHUTDOWN Strategy"), ("Risk-1.log", "SHUTDOWN Risk"),
        ("Exchange-1.log", "SHUTDOWN Exchange"),
    ):
        file = logs / filename
        require(file.read_text(encoding="utf-8").splitlines().count(expected) == 1,
                f"{file} does not have its unique shutdown acknowledgment")

    for name, code in (("ephemeral-replay", "HistoryUnavailable"), ("telemetry-retired", "NotActive")):
        stdout, stderr = logs / f"{name}.stdout", logs / f"{name}.stderr"
        require(stdout.stat().st_size == 0 and stderr.read_text(encoding="utf-8").startswith(f"{code} at "),
                f"{stderr} does not retain the expected {code} error")

    file = logs / "recorded-order-replay.stdout"
    lines = file.read_text(encoding="utf-8").splitlines()
    headers = [line for line in lines if line.startswith("producer=")]
    fields = [line for line in lines if line.startswith('  [1] "BusinessId" uint64 = ')]
    require(len(headers) == 3 and fields == [f'  [1] "BusinessId" uint64 = {id_}' for id_ in (1, 2, 3)],
            f"{file} does not contain the three recorded orders in Queue order")


def run_attempt(pair, lane, directory, executable, inspector):
    directory.mkdir()
    with tempfile.TemporaryDirectory(prefix="angaria-trading-cost-") as temporary:
        workspace = Path(temporary) / "workspace"
        commands = {
            "baseline": [PRIMER / "run_trading.py", executable, PRIMER / "trading.toml",
                         "--acceptance", "all_destinations", "--quotes", "recover_from_log",
                         "--selection", "strict"],
            "release": [PRIMER / "run_trading_release.py", executable, inspector, PRIMER / "trading-release.toml"],
        }
        argv = [sys.executable, "-B", *map(str, commands[lane]), "--workspace", str(workspace)]
        record = {"lane": lane, "pair": pair, "argv": argv, "warmup": pair == 0,
                  "started_ns": None, "finished_ns": None, "elapsed_ns": None,
                  "returncode": None, "failure": None}
        write_json(directory / "attempt.json", record)
        process = None
        try:
            with (directory / "stdout.log").open("wb") as stdout, (directory / "stderr.log").open("wb") as stderr:
                record["started_ns"] = time.perf_counter_ns()
                process = subprocess.Popen(argv, cwd=ROOT, stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr,
                                           start_new_session=True)
                record["returncode"] = process.wait(timeout=TIMEOUT_SECONDS)
                record["finished_ns"] = time.perf_counter_ns()
        except BaseException as error:
            record["failure"] = f"{type(error).__name__}: {error}"
            if process is not None:
                try:
                    os.killpg(process.pid, signal.SIGKILL)
                except ProcessLookupError:
                    pass
                record["returncode"] = process.wait()
            raise
        finally:
            if record["started_ns"] is not None:
                if record["finished_ns"] is None:
                    record["finished_ns"] = time.perf_counter_ns()
                record["elapsed_ns"] = record["finished_ns"] - record["started_ns"]
            write_json(directory / "attempt.json", record)
            preserve_workspace(workspace, directory / "workspace")


def validate_attempt(pair, lane, directory, previous_finish):
    record = json.loads((directory / "attempt.json").read_text(encoding="utf-8"))
    label = directory.name
    require((record["pair"], record["lane"], record["warmup"]) == (pair, lane, pair == 0),
            f"{label} has the wrong lane or round")
    require(record["returncode"] == 0 and record["failure"] is None, f"{label} failed; see its logs")
    elapsed = record["elapsed_ns"]
    started, finished = record["started_ns"], record["finished_ns"]
    require(type(started) is int and type(finished) is int and previous_finish <= started < finished and
            type(elapsed) is int and elapsed == finished - started, f"{label} has an invalid timing interval")
    reports = (directory / "stdout.log").read_text(encoding="utf-8").splitlines()
    expected = (COMMON_REPORT,) if lane == "release" else (COMMON_REPORT, POLICY_REPORT)
    if lane == "release":
        expected += RELEASE_REPORTS
    for marker in expected:
        require(reports.count(marker) == 1, f"{label} is missing its unique report {marker!r}")
    require((directory / "stderr.log").is_file(), f"{label} has no retained stderr")
    workspace = directory / "workspace"
    require((workspace / "settings.toml").is_file(), f"{label} has no retained settings")
    audit_lines = (workspace / "audit-trace.txt").read_text(encoding="utf-8").splitlines()
    require(sorted(audit_lines) == sorted(AUDIT_LINES), f"{label} does not contain the eight exact audit effects")
    for role in ROLE_LOGS:
        require((workspace / "logs" / role).stat().st_size > 0, f"{label} has an empty role transcript {role}")
    if lane == "release":
        validate_operator_logs(workspace / "logs")
    return elapsed, finished


def collect(args):
    executable = args.executable.resolve(strict=True)
    inspector = args.inspector.resolve(strict=True)
    output = args.output.resolve()
    attempts = output / "attempts"
    attempts.mkdir()
    inputs = (
        executable, inspector, PRIMER / "run_trading.py", PRIMER / "trading.toml",
        PRIMER / "run_trading_release.py", PRIMER / "trading-release.toml", Path(__file__),
    )
    write_json(output / "inputs.json", {
        "format": FORMAT, "pairs": args.pairs, "python": sys.version,
        "input_sha256": {file.name: digest(file) for file in inputs},
    })
    previous_finish = 0
    for pair, lane, name in attempt_plan(args.pairs):
        print(f"Running {name}", flush=True)
        directory = attempts / name
        run_attempt(pair, lane, directory, executable, inspector)
        _, previous_finish = validate_attempt(pair, lane, directory, previous_finish)


def statistics(values):
    ordered = sorted(values)
    return {
        "p50_ns": median(ordered), "p95_ns": ordered[ceil(len(ordered) * 0.95) - 1],
        "min_ns": ordered[0], "max_ns": ordered[-1],
    }


def summarize(output):
    manifest = json.loads((output / "inputs.json").read_text(encoding="utf-8"))
    require(manifest["format"] == FORMAT, "Unknown walkthrough benchmark format")
    pairs = manifest["pairs"]
    require(type(pairs) is int and pairs >= 1, "Expected at least one measured pair")
    attempts = output / "attempts"
    plan = list(attempt_plan(pairs))
    require({entry.name for entry in attempts.iterdir()} == {name for _, _, name in plan},
            "Attempt inventory does not match the measured and warmup plan")
    times = {lane: [] for lane in LANES}
    previous_finish = 0
    for pair, lane, name in plan:
        elapsed, previous_finish = validate_attempt(pair, lane, attempts / name, previous_finish)
        if pair:
            times[lane].append(elapsed)

    evidence = hashlib.sha256()
    for file in sorted([output / "inputs.json", *(entry for entry in attempts.rglob("*") if entry.is_file())]):
        evidence.update(f"{file.relative_to(output).as_posix()}\t{digest(file)}\n".encode("utf-8"))
    baseline, release = times["baseline"], times["release"]
    return {
        "pairs": pairs,
        "warmup_pairs": 1,
        "verified_attempts": len(plan),
        "attempt_evidence_sha256": evidence.hexdigest(),
        "scenarios": {lane: statistics(values) for lane, values in times.items()},
        "median_paired_delta_ns": median(new - old for old, new in zip(baseline, release)),
        "median_paired_change_pct": median(100.0 * (new / old - 1) for old, new in zip(baseline, release)),
    }


def positive_count(text):
    value = int(text)
    if value < 1:
        raise argparse.ArgumentTypeError("expected a positive pair count")
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="action", required=True)
    collect_parser = commands.add_parser("collect", help="collect matched attempts into an existing evidence directory")
    collect_parser.add_argument("executable", type=Path)
    collect_parser.add_argument("inspector", type=Path)
    collect_parser.add_argument("output", type=Path)
    collect_parser.add_argument("--pairs", type=positive_count, default=DEFAULT_PAIRS)
    verify_parser = commands.add_parser("verify", help="reconstruct the summary from restored raw attempts")
    verify_parser.add_argument("output", type=Path)
    verify_parser.add_argument("summary", type=Path)
    args = parser.parse_args()
    try:
        if args.action == "collect":
            collect(args)
        else:
            write_json(args.summary, summarize(args.output))
    except (OSError, ValueError, subprocess.SubprocessError) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
