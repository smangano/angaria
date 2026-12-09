"""Pool verified Mac cohorts and keep the hosted paced comparison beside them."""
import argparse
import json
from pathlib import Path
import sys

sys.path.insert(0, str(Path.cwd() / "benchmarks"))
import tier2_transport_ab as matched


def summary(archive, hosted_summary):
    records = []
    for index, cohort in enumerate(("one", "two", "three", "extended-paced", "extended-unpaced")):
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
    return dict(mac=matched.summarize(records),
                hosted_paced=next(row for row in hosted if row["case"] == "paced100k"),
                measured_attempts=len(records),
                measured_publications=sum(row["metrics"]["verified"] for row in records))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("hosted_summary", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    options.output.write_text(json.dumps(summary(options.archive, options.hosted_summary),
                                        indent=2, sort_keys=True) + "\n")
