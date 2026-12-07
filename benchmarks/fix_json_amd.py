#!/usr/bin/env python3
"""Compare three FIX/JSON receive implementations in matched IPC trials."""

import argparse
from itertools import permutations, product
from pathlib import Path
import re
import shutil
import tempfile

import fix_json_ipc as fix
import fix_json_receive_ab as ab
import loss_study as loss


FORMAT = "angaria-fix-json-amd-v1"
REVISIONS = ("baseline", "wide", "compact")
PROFILES = ("recover-none", "recover-required")
SIZES = (72, 1024)
CREDITS = (8, 64)
ORDERS = tuple(permutations(REVISIONS))
DRIVER = Path(__file__).resolve()
DRIVERS = (DRIVER, ab.DRIVER)


def plan(smoke):
    templates = {(a["format"], a["payload_bytes"], a["profile"]): a["workload"] for a in fix.plan(smoke)
                 if a["round"] == 1 and a["profile"] in PROFILES}
    cases = tuple(product(fix.PAYLOADS, SIZES, CREDITS))
    attempts = []
    for index, revisions in enumerate(ORDERS[:1] if smoke else ORDERS):
        offset = 3 * index % len(cases)
        ordered = cases[offset:] + cases[:offset]
        profiles = PROFILES
        if index % 2:
            ordered, profiles = ordered[::-1], profiles[::-1]
        for fixture, size, credits in ordered:
            for profile in profiles:
                workload = dict(templates[fixture, size, profile], ring_slots=credits)
                for position, revision in enumerate(revisions, 1):
                    attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, position=position, revision=revision,
                                         format=fixture, payload_bytes=size, profile=profile, workload=workload))
    return attempts


def validate_sources(sources):
    loss.require(set(sources) == set(REVISIONS) and len({source["commit"] for source in sources.values()}) == 3,
                 "Three distinct revisions are required")
    baseline = sources["baseline"]
    for side in REVISIONS[1:]:
        ab.validate_sources(dict(base=baseline, head=sources[side]))


def validate_builds(builds):
    baseline = builds["baseline"]
    loss.require(set(builds) == set(REVISIONS) and len({build["binary"] for build in builds.values()}) == 3 and
                 all(build["settings"] == baseline["settings"] and build["compiler"] == baseline["compiler"]
                     for build in builds.values()), "Builds must use distinct executables and matching compilers/settings")


def prepare(options, attempts, format_):
    output = options.output.resolve()
    roots, commits, binaries = {}, {}, {}
    for side in REVISIONS:
        roots[side] = getattr(options, f"{side}_root").resolve(strict=True)
        commits[side] = getattr(options, f"{side}_commit")
        loss.require(re.fullmatch(r"[0-9a-f]{40}", commits[side]), "Use full source commit IDs")
        binaries[side] = (getattr(options, f"{side}_build") / "angaria_loss_comparison").resolve(strict=True)
    sources = {side: ab.source_inputs(roots[side], commits[side]) for side in REVISIONS}
    validate_sources(sources)
    host = fix.host_identity()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    for driver in DRIVERS:
        shutil.copyfile(driver, output / driver.name)
    files, builds = {}, {}
    for side in REVISIONS:
        files[side], builds[side] = ab.retain_build(roots[side], binaries[side], output / side)
    validate_builds(builds)
    manifest = dict(format=format_, complete=False, smoke=options.smoke, sources=sources, builds=builds, host=host,
                    runner=options.runner, dependency=loss.ipc.pinned_dependency(),
                    drivers_sha256={driver.name: loss.sha256(driver) for driver in DRIVERS},
                    attempts=attempts, raw_sha256={}, failures=[])
    loss.write_json(output / "manifest.json", manifest)
    return output, roots, commits, binaries, files, manifest


def complete(output, roots, commits, files, manifest):
    manifest["sources_after"] = {side: ab.source_inputs(roots[side], commits[side]) for side in REVISIONS}
    manifest["build_sha256_after"] = {
        side: {name: loss.sha256(path) for name, path in files[side].items()} for side in REVISIONS
    }
    loss.require(manifest["sources_after"] == manifest["sources"] and all(
        manifest["build_sha256_after"][side] == manifest["builds"][side]["sha256"] for side in REVISIONS),
        "Source or build artifact changed during collection")
    manifest["complete"] = not manifest["failures"] and len(manifest["raw_sha256"]) == len(manifest["attempts"])
    loss.write_json(output / "manifest.json", manifest)


def collect(options):
    attempts = plan(options.smoke)
    output, roots, commits, binaries, files, manifest = prepare(options, attempts, FORMAT)
    for request in attempts:
        ab.collect_attempt(binaries[request["revision"]], request, output, manifest)
    complete(output, roots, commits, files, manifest)
    loss.require(manifest["complete"], "Comparison timed attempts are incomplete")


def reconstruct(evidence, manifest, attempts):
    loss.require(manifest["complete"] is True and not manifest["failures"], "Incomplete or failed collection")
    loss.require(manifest["drivers_sha256"] == {driver.name: loss.sha256(driver) for driver in DRIVERS} ==
                 {driver.name: loss.sha256(evidence / driver.name) for driver in DRIVERS},
                 "Use the original benchmark scripts for reconstruction")
    loss.require(manifest["sources"] == manifest["sources_after"], "Source provenance changed")
    validate_sources(manifest["sources"])
    loss.require(manifest["dependency"] == loss.ipc.pinned_dependency(), "Nanomsg dependency differs")
    validate_builds(manifest["builds"])
    for side, build in manifest["builds"].items():
        hashes = build["sha256"]
        loss.require(hashes == manifest["build_sha256_after"][side], f"{side} build provenance changed")
        for name, digest in hashes.items():
            if name not in ab.BUILD_BINARIES:
                path = evidence / side / "provenance" / name
                loss.require(Path(name).name == name and not path.is_symlink() and loss.sha256(path) == digest,
                             f"{side} build provenance differs: {name}")
        settings = loss.provenance.cache_values(evidence / side / "provenance" / "CMakeCache.txt")
        loss.require(build["settings"] == {name: settings.get(name, "") for name in ab.BUILD_SETTINGS},
                     f"{side} settings do not match the retained build cache")

    loss.require(manifest["attempts"] == attempts, "Retained schedule differs from the benchmark plan")
    names = {f"raw/attempt-{attempt['attempt']:04d}.tar.gz" for attempt in attempts}
    loss.require(names == set(manifest["raw_sha256"]) == {
        f"raw/{file.name}" for file in (evidence / "raw").iterdir()}, "Raw attempt inventory differs")
    for request in attempts:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        path = evidence / name
        loss.require(path.is_file() and not path.is_symlink() and loss.sha256(path) == manifest["raw_sha256"][name],
                     f"Attempt SHA-256 differs: {name}")
        with tempfile.TemporaryDirectory(prefix="fix-amd-verify-") as temporary:
            directory = Path(temporary)
            loss.source.extract_attempt(path, directory)
            result = ab.verify_attempt(directory, request, manifest)
            loss.require(result == loss.load_json((directory / "report.json").read_text()), "Derived attempt differs")
            yield request, ab.run_metrics(directory, request, result)


def verify(options):
    evidence = options.evidence.resolve(strict=True)
    manifest = loss.load_json((evidence / "manifest.json").read_text())
    loss.require(manifest["format"] == FORMAT, "Use timed comparison evidence")
    attempts = plan(manifest["smoke"])
    cells = {}
    for request, metrics in reconstruct(evidence, manifest, attempts):
        key = (request["format"], request["payload_bytes"], request["workload"]["ring_slots"],
               request["profile"], request["revision"])
        cells.setdefault(key, []).append(metrics)
    summary = dict(format=FORMAT, runner=manifest["runner"], host=manifest["host"], attempts=len(attempts),
                   rounds=1 if manifest["smoke"] else len(ORDERS), sizes=list(SIZES), credits=list(CREDITS),
                   smoke=manifest["smoke"],
                   sources={side: {field: manifest["sources"][side][field] for field in ("commit", "version")}
                            for side in REVISIONS},
                   cells=[dict(format=fixture, payload_bytes=size, credits=credits, profile=profile,
                               revision=side, run_metrics=runs)
                          for (fixture, size, credits, profile, side), runs in sorted(cells.items())])
    loss.write_json(options.summary, summary)
    print(f"Verified {len(attempts)} receive comparisons from original worker samples and fixture hashes")


def collection_arguments(parser):
    for side in REVISIONS:
        parser.add_argument(f"--{side}-root", type=Path, required=True)
        parser.add_argument(f"--{side}-build", type=Path, required=True)
        parser.add_argument(f"--{side}-commit", required=True)
    parser.add_argument("--runner", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--smoke", action="store_true")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    operations = parser.add_subparsers(dest="operation", required=True)
    collection_arguments(operations.add_parser("collect"))
    profiling = operations.add_parser("profile")
    collection_arguments(profiling)
    profiling.add_argument("--perf-executable", default="")
    profiling.add_argument("--perf-config", type=Path, required=True)
    checking = operations.add_parser("verify")
    checking.add_argument("--evidence", type=Path, required=True)
    checking.add_argument("--summary", type=Path, required=True)
    options = parser.parse_args()
    if options.operation == "collect":
        collect(options)
    elif options.operation == "profile":
        from fix_json_amd_perf import profile
        profile(options)
    else:
        verify(options)


if __name__ == "__main__":
    main()
