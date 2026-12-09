"""Pool verified local cohorts and keep the corresponding hosted control."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path.cwd() / "benchmarks"))
import tier2_transport_ab as matched


def summary(archive, hosted_summary, platform):
    cohorts = ("one", "two", "three")
    if platform == "mac":
        cohorts += ("extended-paced", "extended-unpaced")
    records = []
    for index, cohort in enumerate(cohorts):
        block = archive / cohort
        manifest = json.loads((block / "manifest.json").read_text())
        if manifest["failures"] or not (block / "summary.json").is_file():
            raise ValueError(f"Replay must pass before collecting the summary for {cohort}")
        for line in (block / "reports.jsonl").read_text().splitlines():
            row = json.loads(line)
            request = row["request"]
            if cohort.startswith("extended"):
                request["case"] += "-long"
            else:
                request["round"] += 4 * index
            records.append(row)

    hosted = json.loads(hosted_summary.read_text())
    reference_case = "paced100k" if platform == "mac" else "depth1"
    reference_key = "hosted_paced" if platform == "mac" else "hosted_pressure"
    return {platform: matched.summarize(records),
            reference_key: next(row for row in hosted if row["case"] == reference_case),
            "measured_attempts": len(records),
            "measured_publications": sum(row["metrics"]["verified"] for row in records)}


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("hosted_summary", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--platform", choices=("mac", "linux-arm64"), default="mac")
    options = parser.parse_args()
    platform = "neo" if options.platform == "linux-arm64" else options.platform
    options.output.write_text(json.dumps(summary(options.archive, options.hosted_summary, platform),
                                        indent=2, sort_keys=True) + "\n")
