#!/usr/bin/env python3
"""Collect and verify focused Session text pool costs from original attempts."""

import argparse
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import tempfile
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from loss_study import load_json, require, sha256, write_json


VERSION = "0.9.4"
HOSTS = ("MacStudio", "Neo")
CODEC_ITERATIONS = 200000
INTERN_ITERATIONS = 20000
CODEC_WARMUPS = 20000
DUPLICATE_WARMUPS = 2000
TIMEOUT_S = 120
ITERATIONS = {
    "encode_into": CODEC_ITERATIONS,
    "decode": CODEC_ITERATIONS,
    "validate": CODEC_ITERATIONS,
    "intern_symbol_fresh": INTERN_ITERATIONS,
    "intern_symbol_duplicate": INTERN_ITERATIONS,
    "intern_string_fresh": INTERN_ITERATIONS,
    "intern_string_duplicate": INTERN_ITERATIONS,
}
# Independent golden wire bytes hold Symbol ordinal 2 and string ordinal 3.
FIXTURE = dict(id="symbol-string-v1", payload_bytes=12, text_bytes=88, symbol_bytes=15,
               string_bytes=73, fingerprint=16284562152958654356)
ARTIFACTS = ("command.json", "stdout.json", "stderr.log", "result.json")


def plan():
    return [dict(number=index + 1, rotation=index % 3) for index in range(9)]


def read_json(path):
    return load_json(path.read_text(encoding="utf-8"))


def command(attempt, manifest):
    session = Path(manifest["session_root"]) / f"s{attempt['number']:02}"
    argv = [manifest["build"]["binary"], str(session), str(CODEC_ITERATIONS),
            str(INTERN_ITERATIONS), str(attempt["rotation"])]
    cpu = manifest["cpu"]
    return argv if cpu is None else ["taskset", "-c", str(cpu), *argv]


def candidate_build(source, binary):
    commit = subprocess.check_output(("git", "-C", source, "rev-parse", "HEAD"), text=True).strip()
    status = subprocess.check_output(("git", "-C", source, "status", "--porcelain", "--untracked-files=no"),
                                     text=True)
    require(not status, "Use a clean pinned candidate checkout")
    return dict(commit=commit, version=(source / "VERSION").read_text(encoding="utf-8").strip(),
                binary=str(binary), binary_sha256=sha256(binary),
                driver_sha256=sha256(source / "benchmarks/text_pool_cost.cpp"))


def check_manifest(manifest, expected_commit):
    require(manifest["format"] == 1 and manifest["attempts"] == plan(), "Incorrect timing plan")
    host = manifest["host"]
    cpu = manifest["cpu"]
    require(host in HOSTS, "Unexpected host")
    require((host == "MacStudio" and cpu is None) or (host == "Neo" and type(cpu) is int and cpu >= 0),
            "Mac Studio uses native scheduling and Neo uses one pinned core")
    build = manifest["build"]
    require(build["commit"] == expected_commit and re.fullmatch(r"[0-9a-f]{40}", expected_commit),
            "Unexpected candidate commit")
    require(build["version"] == VERSION, "Unexpected framework version")
    require(Path(build["binary"]).is_absolute() and Path(manifest["session_root"]).is_absolute(),
            "Binary and Session paths must be absolute")
    for key in ("binary_sha256", "driver_sha256"):
        require(re.fullmatch(r"[0-9a-f]{64}", build[key]), f"Invalid candidate {key}")


def exact_object(actual, expected):
    return (isinstance(actual, dict) and actual == expected and
            all(type(actual[key]) is type(value) for key, value in expected.items()))


def check_row(row, attempt):
    expected = dict(version=VERSION, fixture=FIXTURE, rotation=attempt["rotation"], iterations=ITERATIONS,
                    codec_warmups=CODEC_WARMUPS, duplicate_warmups=DUPLICATE_WARMUPS)
    elapsed = row["elapsed_ns"]
    require(exact_object({key: value for key, value in row.items() if key != "elapsed_ns"}, expected),
            "Unexpected fixture, version, warm-up, iteration plan, or order")
    require(exact_object(row["fixture"], FIXTURE), "Fixture geometry or exact Binary fingerprint has changed")
    require(exact_object(row["iterations"], ITERATIONS), "Iteration counts must be positive integers")
    require(isinstance(elapsed, dict) and set(elapsed) == set(ITERATIONS) and
            all(type(value) is int and value > 0 for value in elapsed.values()),
            "Each timed operation must report a positive whole number of nanoseconds")
    return elapsed


def artifact_hashes(directory):
    names = ARTIFACTS + (("failure.txt",) if (directory / "failure.txt").is_file() else ())
    return {name: sha256(directory / name) for name in names}


def run_attempt(attempt, directory, manifest):
    directory.mkdir()
    argv = command(attempt, manifest)
    write_json(directory / "command.json", dict(argv=argv))
    result = dict(returncode=None, timed_out=False)
    failure = None
    try:
        with (directory / "stdout.json").open("xb") as stdout, (directory / "stderr.log").open("xb") as stderr:
            with subprocess.Popen(argv, stdout=stdout, stderr=stderr) as process:
                try:
                    result["returncode"] = process.wait(timeout=TIMEOUT_S)
                except subprocess.TimeoutExpired:
                    result["timed_out"] = True
                    process.kill()
                    result["returncode"] = process.wait()
                    raise
        require(result["returncode"] == 0, f"Child exited {result['returncode']}")
        check_row(read_json(directory / "stdout.json"), attempt)
    except Exception:
        diagnostic = traceback.format_exc()
        (directory / "failure.txt").write_text(diagnostic, encoding="utf-8")
        failure = str(directory / "failure.txt")
        print(f"{failure}\n{diagnostic}", file=sys.stderr)
    finally:
        write_json(directory / "result.json", result)
        write_json(directory / "sha256.json", artifact_hashes(directory))
    return failure


def collect(options):
    output = options.output.resolve()
    output.mkdir()
    binary = options.candidate.resolve(strict=True)
    build = candidate_build(options.candidate_source.resolve(strict=True), binary)
    failures = []
    with tempfile.TemporaryDirectory(prefix="angaria-pool-", dir="/tmp") as temporary:
        manifest = dict(format=1, host=options.host, cpu=options.cpu, build=build, attempts=plan(),
                        session_root=str(Path(temporary).resolve(strict=True)))
        check_manifest(manifest, options.commit)
        write_json(output / "manifest.json", manifest)
        for attempt in manifest["attempts"]:
            print(f"{attempt['number']}/{len(manifest['attempts'])} rotation {attempt['rotation']}", flush=True)
            failure = run_attempt(attempt, output / f"{attempt['number']:02}", manifest)
            if failure:
                failures.append(failure)
    write_json(output / "failures.json", failures)
    require(not failures, f"Incomplete timing cohort. Retained diagnostics: {failures}")
    require(sha256(binary) == build["binary_sha256"], "Candidate executable changed during timing")


def verify_attempt(evidence, attempt, manifest):
    directory = evidence / f"{attempt['number']:02}"
    try:
        require(not (directory / "failure.txt").exists(), "A failed attempt remains in this cohort")
        require(read_json(directory / "sha256.json") == artifact_hashes(directory), "Raw artifact checksums differ")
        require(exact_object(read_json(directory / "result.json"), dict(returncode=0, timed_out=False)),
                "Child exit failed")
        require(read_json(directory / "command.json") == dict(argv=command(attempt, manifest)),
                "Command differs from the plan")
        return check_row(read_json(directory / "stdout.json"), attempt)
    except (OSError, ValueError, TypeError, KeyError) as error:
        raise ValueError(f"{directory}: {error}") from error


def verify(options):
    manifest = read_json(options.evidence / "manifest.json")
    check_manifest(manifest, options.commit)
    failures = read_json(options.evidence / "failures.json")
    require(failures == [], f"Incomplete timing cohort. Retained diagnostics: {failures}")
    samples = {name: [] for name in ITERATIONS}
    for attempt in manifest["attempts"]:
        elapsed = verify_attempt(options.evidence, attempt, manifest)
        for name, iterations in ITERATIONS.items():
            samples[name].append(elapsed[name] / iterations)
    costs = {name: dict(median=median(values), minimum=min(values), maximum=max(values), attempts=values)
             for name, values in samples.items()}
    write_json(options.output, dict(host=manifest["host"], cpu=manifest["cpu"], commit=options.commit,
                                    version=VERSION, fixture=FIXTURE, iterations=ITERATIONS,
                                    attempts=len(manifest["attempts"]), nanoseconds_per_operation=costs))
    print(f"Verified {len(manifest['attempts'])} original text pool attempts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    collecting = modes.add_parser("collect")
    collecting.add_argument("--candidate", type=Path, required=True)
    collecting.add_argument("--candidate-source", type=Path, required=True)
    collecting.add_argument("--host", choices=HOSTS, required=True)
    collecting.add_argument("--cpu", type=int)
    checking = modes.add_parser("verify")
    checking.add_argument("evidence", type=Path)
    for mode in (collecting, checking):
        mode.add_argument("--commit", required=True)
        mode.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    if options.mode == "collect":
        collect(options)
    else:
        verify(options)


if __name__ == "__main__":
    main()
