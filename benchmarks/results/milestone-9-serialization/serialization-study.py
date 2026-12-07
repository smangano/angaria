#!/usr/bin/env python3
"""Collect and verify matched compound serialization costs."""

import argparse
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import re
from statistics import median
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
pool_path = Path(__file__).resolve().parent.with_name("milestone-9-text-pools") / "pool-study.py"
pool_spec = spec_from_file_location("angaria_pool_study", pool_path)
pool = module_from_spec(pool_spec)
pool_spec.loader.exec_module(pool)


VERSION = "0.9.6"
LANES = ("binary", "json", "xml", "csv", "text")
OPERATIONS = ("serialize", "parse")
ITERATIONS = 50000
COHORTS = 10
# Independently authored canonical fixture bytes in the driver.
GEOMETRY = {
    "binary": (33, 3481668504011811364),
    "json": (41, 4612688884315970661),
    "xml": (257, 13198542524576451368),
    "csv": (47, 16972081617416191954),
    "text": (73, 17701886843045500512),
}
FIXTURE = {lane: dict(fields=4, payload_bytes=size, fingerprint=fingerprint, warmups=5000)
           for lane, (size, fingerprint) in GEOMETRY.items()}


def plan():
    attempts = []
    for index in range(COHORTS):
        start = index % len(LANES)
        for lane in LANES[start:] + LANES[:start]:
            attempts.append(dict(number=len(attempts) + 1, round=index + 1, lane=lane,
                                 rotation=index % len(OPERATIONS)))
    return attempts


def candidate_build(source, binary):
    commit = subprocess.check_output(("git", "-C", source, "rev-parse", "HEAD"), text=True).strip()
    status = subprocess.check_output(("git", "-C", source, "status", "--porcelain", "--untracked-files=no"), text=True)
    pool.require(not status, "Use a clean pinned candidate checkout")
    return dict(commit=commit, version=(source / "VERSION").read_text(encoding="utf-8").strip(),
                binary=str(binary), binary_sha256=pool.sha256(binary),
                driver_sha256=pool.sha256(source / "benchmarks/serialization_cost.cpp"))


def check_manifest(manifest, commit):
    pool.require(manifest["format"] == 1 and manifest["attempts"] == plan(), "Incorrect timing plan")
    host = manifest["host"]
    cpu = manifest["cpu"]
    pool.require((host == "MacStudio" and cpu is None) or (host == "Neo" and type(cpu) is int and cpu >= 0),
                 "Mac Studio uses native scheduling and Neo uses one pinned core")
    build = manifest["build"]
    pool.require(build["commit"] == commit and re.fullmatch(r"[0-9a-f]{40}", commit), "Unexpected candidate commit")
    pool.require(build["version"] == VERSION and Path(build["binary"]).is_absolute(), "Unexpected candidate build")
    for key in ("binary_sha256", "driver_sha256"):
        pool.require(re.fullmatch(r"[0-9a-f]{64}", build[key]), f"Invalid candidate {key}")


def command(attempt, manifest):
    argv = [manifest["build"]["binary"], attempt["lane"], str(ITERATIONS), str(attempt["rotation"])]
    cpu = manifest["cpu"]
    return argv if cpu is None else ["taskset", "-c", str(cpu), *argv]


def check_row(row, attempt):
    expected = dict(version=VERSION, workload=attempt["lane"], operations=ITERATIONS,
                    rotation=attempt["rotation"], **FIXTURE[attempt["lane"]])
    pool.require(pool.exact_object({key: value for key, value in row.items()
                                   if key not in ("value_bytes", "elapsed_ns")}, expected),
                 "Fixture, version, iteration plan, or operation order changed")
    pool.require(type(row["value_bytes"]) is int and row["value_bytes"] > 0, "Invalid native PayloadValue size")
    elapsed = row["elapsed_ns"]
    pool.require(set(elapsed) == set(OPERATIONS) and
                 all(type(value) is int and value > 0 for value in elapsed.values()),
                 "Each elapsed duration must be a positive integer")
    return elapsed


def run_attempt(attempt, directory, manifest):
    directory.mkdir()
    argv = command(attempt, manifest)
    pool.write_json(directory / "command.json", dict(argv=argv))
    result = dict(returncode=None, timed_out=False)
    failure = None
    try:
        with (directory / "stdout.json").open("xb") as stdout, (directory / "stderr.log").open("xb") as stderr:
            with subprocess.Popen(argv, stdout=stdout, stderr=stderr) as process:
                try:
                    result["returncode"] = process.wait(timeout=pool.TIMEOUT_S)
                except subprocess.TimeoutExpired:
                    result["timed_out"] = True
                    process.kill()
                    result["returncode"] = process.wait()
                    raise
        pool.require(result["returncode"] == 0, f"Child exited {result['returncode']}")
        check_row(pool.read_json(directory / "stdout.json"), attempt)
    except Exception:
        diagnostic = traceback.format_exc()
        (directory / "failure.txt").write_text(diagnostic, encoding="utf-8")
        failure = str(directory / "failure.txt")
        print(f"{failure}\n{diagnostic}", file=sys.stderr)
    finally:
        pool.write_json(directory / "result.json", result)
        pool.write_json(directory / "sha256.json", pool.artifact_hashes(directory))
    return failure


def collect(options):
    output = options.output.resolve()
    output.mkdir()
    binary = options.candidate.resolve(strict=True)
    build = candidate_build(options.source.resolve(strict=True), binary)
    manifest = dict(format=1, host=options.host, cpu=options.cpu, build=build, attempts=plan())
    check_manifest(manifest, options.commit)
    pool.write_json(output / "manifest.json", manifest)
    failures = []
    for attempt in manifest["attempts"]:
        print(f"{attempt['number']}/{len(manifest['attempts'])} {attempt['lane']} rotation {attempt['rotation']}",
              flush=True)
        failure = run_attempt(attempt, output / f"{attempt['number']:02}", manifest)
        if failure:
            failures.append(failure)
    pool.write_json(output / "failures.json", failures)
    pool.require(not failures, f"Incomplete timing cohort. Retained diagnostics: {failures}")
    pool.require(pool.sha256(binary) == build["binary_sha256"], "Candidate executable changed during timing")


def verify_attempt(evidence, attempt, manifest):
    directory = evidence / f"{attempt['number']:02}"
    try:
        pool.require(not (directory / "failure.txt").exists(), "A failed attempt remains in the timing cohort")
        pool.require(pool.read_json(directory / "sha256.json") == pool.artifact_hashes(directory),
                     "Raw artifact checksums differ")
        pool.require(pool.exact_object(pool.read_json(directory / "result.json"), dict(returncode=0, timed_out=False)),
                     "Child exit failed")
        pool.require(pool.read_json(directory / "command.json") == dict(argv=command(attempt, manifest)),
                     "Command differs from the plan")
        return check_row(pool.read_json(directory / "stdout.json"), attempt)
    except (OSError, ValueError, TypeError, KeyError) as error:
        raise ValueError(f"{directory}: {error}") from error


def distribution(values):
    return dict(median=median(values), minimum=min(values), maximum=max(values), attempts=values)


def verify(options):
    manifest = pool.read_json(options.evidence / "manifest.json")
    check_manifest(manifest, options.commit)
    failures = pool.read_json(options.evidence / "failures.json")
    pool.require(failures == [], f"Incomplete timing cohort. Retained diagnostics: {failures}")
    samples = {lane: {operation: [] for operation in OPERATIONS} for lane in LANES}
    for attempt in manifest["attempts"]:
        elapsed = verify_attempt(options.evidence, attempt, manifest)
        for operation in OPERATIONS:
            samples[attempt["lane"]][operation].append(elapsed[operation] / ITERATIONS)
    costs = {lane: {operation: distribution(values) for operation, values in timings.items()}
             for lane, timings in samples.items()}
    paired = {
        f"{lane}_vs_binary": {
            operation: distribution([(new / old - 1) * 100 for new, old in
                                     zip(samples[lane][operation], samples["binary"][operation])])
            for operation in OPERATIONS
        }
        for lane in LANES if lane != "binary"
    }
    pool.write_json(options.output, dict(host=manifest["host"], cpu=manifest["cpu"], commit=options.commit,
                                        version=VERSION, fixture=FIXTURE, iterations=ITERATIONS,
                                        attempts=len(manifest["attempts"]), cohorts=COHORTS,
                                        nanoseconds_per_operation=costs, paired_percent=paired))
    print(f"Verified {len(manifest['attempts'])} original serialization attempts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_subparsers(dest="mode", required=True)
    collecting = modes.add_parser("collect")
    collecting.add_argument("--source", type=Path, required=True)
    collecting.add_argument("--candidate", type=Path, required=True)
    collecting.add_argument("--host", choices=pool.HOSTS, required=True)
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
