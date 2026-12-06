#!/usr/bin/env python3
"""Pair the Milestone 6 and 8 builds in the same 64-byte, 64-credit IPC case."""
import argparse
import json
from pathlib import Path
import shutil
import sys


SUITE = "paired-milestone-8-final-ordinary"
PRESET = "m86-ordinary"
CASES = ("credit-64",)
RUNTIME = "public-send"
DRIVER = Path(__file__).resolve()


def setup(root):
    sys.path.insert(0, str(root / "benchmarks"))
    import ownership_performance as paired

    canonical_cases, canonical_attempts = paired.qualification.plan(False, RUNTIME)

    def plan(preset):
        paired.ipc.check(preset == PRESET, "Unexpected confirmation preset")
        case_plans = {
            case: list(dict.fromkeys(attempt["round"] for attempt in canonical_attempts if attempt["case"] == case))
            for case in CASES
        }
        cases = {case: canonical_cases[case] for case in CASES}
        attempts = []
        for block in range(6):
            case_order = CASES if block % 2 == 0 else CASES[::-1]
            revisions = paired.REVISIONS if block % 2 == 0 else paired.REVISIONS[::-1]
            for case in case_order:
                rounds = case_plans[case]
                round_number = rounds[block % len(rounds)]
                profiles = [
                    attempt["profile"] for attempt in canonical_attempts
                    if attempt["case"] == case and attempt["round"] == round_number
                ]
                paired.ipc.check(tuple(sorted(profiles)) == tuple(sorted(paired.PROFILES)),
                                 "Canonical ordinary profile order differs")
                for profile in profiles:
                    pair = len(attempts) // 2 + 1
                    for revision in revisions:
                        attempts.append({
                            "attempt": len(attempts) + 1, "case": case, "profile": profile,
                            "revision": revision, "round": block + 1, "pair": pair,
                            "position": (len(attempts) % 6) + 1,
                        })
        return cases, attempts

    paired.PRESETS = {PRESET: SUITE}
    paired.PROFILES = paired.qualification.PUBLIC_SEND_PROFILES
    paired.PREFLIGHT = paired.PREFLIGHT.replace(
        'angaria_profile="public-recorded"', 'angaria_profile="public-send-recorded"')
    paired.plan = plan
    return paired


def collect(paired, options):
    options.preset = PRESET
    options.no_plots = True
    source_snapshot = paired.runner_source
    original_driver = options.output.resolve() / DRIVER.name

    def runner_source(commit, preset):
        if not original_driver.exists():
            shutil.copyfile(DRIVER, original_driver)
        digest = paired.ipc.sha256(DRIVER)
        paired.ipc.check(paired.ipc.sha256(original_driver) == digest, "Archived driver differs")
        snapshot = source_snapshot(commit, preset)
        snapshot["driver"] = {"archive_path": DRIVER.name, "sha256": digest}
        return snapshot

    paired.runner_source = runner_source
    paired.collect(options)


def verify(paired, output):
    manifest = paired.qualification.load_json((output / "manifest.json").read_text())
    source = manifest["runner_source"]
    archived = source["driver"]
    digest = paired.ipc.sha256(DRIVER)
    paired.ipc.check(archived["archive_path"] == DRIVER.name and archived["sha256"] == digest and
                     paired.ipc.sha256(output / DRIVER.name) == digest, "Confirmation driver identity differs")
    inputs = (*paired.INPUTS, *paired.qualification.SCRIPT_INPUTS)
    for name in inputs:
        paired.ipc.check(source["sha256"][name] == paired.ipc.sha256(paired.ROOT / name),
                         "Use the original confirmation verifier source: " + name)
    reports, checked = paired.reconstruct(output)
    paired.verify_summary(output, reports, checked, required=True)
    print(f"Verified {len(reports)} confirmation attempts from retained raw archives")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--head-root", type=Path, required=True,
                        help="source checkout for the integration candidate and existing collector")
    commands = parser.add_subparsers(dest="action", required=True)
    collecting = commands.add_parser("collect")
    collecting.add_argument("--base-root", type=Path, required=True)
    for revision in ("base", "head"):
        collecting.add_argument("--" + revision + "-executable", type=Path, required=True)
        collecting.add_argument("--" + revision + "-commit", required=True)
    collecting.add_argument("--output", type=Path, required=True)
    collecting.add_argument("--host-label", required=True)
    collecting.add_argument("--timeout", type=int, default=90)
    collecting.add_argument("--start-lead-ms", type=int, default=100)
    commands.add_parser("verify").add_argument("output", type=Path)
    commands.add_parser("plan")
    options = parser.parse_args()

    paired = setup(options.head_root.resolve(strict=True))
    if options.action == "collect":
        paired.ipc.check(1 <= options.timeout <= 600 and 1 <= options.start_lead_ms <= 5000,
                         "Invalid timing bounds")
        collect(paired, options)
    elif options.action == "verify":
        verify(paired, options.output)
    else:
        cases, attempts = paired.plan(PRESET)
        print(json.dumps({"cases": cases, "attempts": attempts}, sort_keys=True, indent=2))


if __name__ == "__main__":
    main()
