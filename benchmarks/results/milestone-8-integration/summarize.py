#!/usr/bin/env python3
"""Verify original native runs and summarize the Milestone 8 integration pair."""

import argparse
import json
from pathlib import Path, PurePosixPath
import sys

sys.dont_write_bytecode = True

BASELINE = "91b0faeb72273b68cb71e946b501fd08a9ea61bb"
CANDIDATE = "506fe3f92ae038325bfb50965675838c4a4e0e49"
REVISIONS = {"base": {"commit": BASELINE, "version": "0.8.6"},
             "head": {"commit": CANDIDATE, "version": "0.8.7"}}
HOSTS = {"mac": "Mac Studio", "neo": "Neo"}
METRICS = {
    "completed_rate": "completed_per_second",
    "delivery_p50": "delivery_p50_ns",
    "delivery_p99": "delivery_p99_ns",
    "producer_p50": "producer_p50_ns",
    "ack_p99": "ack_p99_ns",
    "cpu_inclusive": "cpu_ns_per_message",
}


def runtime_objects(setup, require):
    path = setup / "runtime-objects.tsv"
    objects = {}
    for line in path.read_text().splitlines():
        fields = line.split("\t")
        require(len(fields) == 2, f"{path}: expected one object path and comparison status")
        name, status = fields
        relative = PurePosixPath(name)
        require(relative.suffix == ".o" and name == relative.as_posix() and
                not relative.is_absolute() and ".." not in relative.parts and name not in objects and
                status in ("byte-identical", "different"), f"{path}: invalid or repeated object comparison {line!r}")
        objects[name] = status
    require(objects, f"{path}: missing runtime object comparisons")
    for side in REVISIONS:
        roster = (setup / f"{side}-runtime-objects.txt").read_text().splitlines()
        require(len(roster) == len(objects) and {PurePosixPath(name).as_posix() for name in roster} == set(objects),
                f"{path}: comparison roster differs from {side} release objects")
    different = sorted(name for name, status in objects.items() if status == "different")
    return {"compared": len(objects), "byte_identical": len(objects) - len(different), "different": different}


def ordinary_results(output, host, paired, qualification):
    manifest = paired.qualification.load_json((output / "manifest.json").read_text())
    qualification.require(manifest["host_label"] == host, f"{output}: unexpected host label")
    for name, expected in REVISIONS.items():
        source = manifest["revisions"][name]["source"]
        qualification.require(all(source[key] == value for key, value in expected.items()),
                              f"{output}: unexpected {name} source pin or version")

    # This shared verifier checks the driver and runner source hashes, and
    # reconstructs both retained summaries from the original archives.
    qualification.ordinary.verify(paired, output)
    summary = paired.qualification.load_json((output / "summary.json").read_text())
    qualification.require(summary["attempts"] == 36, f"{output}: expected 36 ordinary attempts")
    profiles = {key: {"label": label, "base": {}, "head": {}} for key, label in qualification.PROFILES.items()}
    for row in summary["rows"]:
        if row["metric"] in METRICS:
            profiles[row["profile"]][row["revision"]][METRICS[row["metric"]]] = (
                qualification.distribution(row["attempt_values"]))
    changes = {key: {} for key in profiles}
    for row in summary["paired"]:
        if row["metric"] in METRICS:
            before = [item["base"] for item in row["pairs"]]
            after = [item["head"] for item in row["pairs"]]
            changes[row["profile"]][METRICS[row["metric"]]] = (
                qualification.paired_percent(before, after) if all(before) else None)
    return {"attempts": summary["attempts"], "profiles": profiles, "paired_percent_change": changes}


def summarize(head_root, raw):
    head_root = head_root.resolve(strict=True)
    raw = raw.resolve(strict=True)
    # Resolve the shared verifier, the ordinary driver, and the underlying
    # benchmark helpers from the measured source snapshot.
    sys.path.insert(0, str(head_root / "benchmarks" / "results" / "milestone-8-final-qualification"))
    import verify_qualification as qualification

    qualification.require((head_root / "VERSION").read_text().strip() == REVISIONS["head"]["version"],
                          "Use the 0.8.7 source snapshot")
    paired = qualification.ordinary.setup(head_root)
    result = {"baseline": BASELINE, "candidate": CANDIDATE, "baseline_version": REVISIONS["base"]["version"],
              "candidate_version": REVISIONS["head"]["version"], "hosts": {}}
    for key, label in HOSTS.items():
        evidence = raw / key
        setup = evidence / "setup"
        for name, pin in REVISIONS.items():
            qualification.require((setup / f"{name}.commit").read_text().strip() == pin["commit"],
                                  f"{setup}: unexpected {name} source pin")
        composed = evidence / "composed"
        qualification.require("pressure verified 16384 fresh orders and retained replay" in
                              (composed / "pressure.log").read_text().splitlines(),
                              f"{composed}: missing successful pressure transcript")
        result["hosts"][key] = {
            "ordinary": ordinary_results(evidence / "ordinary", label, paired, qualification),
            "composed": qualification.composed_attempt(composed / "pressure", "pressure"),
            "strict": qualification.strict_results(evidence),
            "runtime_objects": runtime_objects(setup, qualification.require),
        }
        print(f"{label}: verified 36 ordinary attempts, one composed pressure attempt, and native tests")
        confirmation = evidence / "ordinary-confirmation"
        if key == "mac":
            result["hosts"][key]["ordinary_confirmation"] = ordinary_results(
                confirmation, label, paired, qualification)
            print(f"{label}: verified all 36 confirmation attempts")
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--head-root", type=Path, required=True)
    parser.add_argument("raw", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    result = summarize(options.head_root, options.raw)
    with options.output.open("x") as stream:
        json.dump(result, stream, sort_keys=True, indent=2, allow_nan=False)
        stream.write("\n")


if __name__ == "__main__":
    main()
