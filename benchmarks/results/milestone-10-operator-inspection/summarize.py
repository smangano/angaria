"""Verify and summarize paired native Task ownership snapshot timings."""

import argparse
import csv
import hashlib
import json
from math import ceil
from pathlib import Path
from statistics import median


TASK_COUNTS = (1, 16, 64)
PAIRS = 120


def summarize(path, tasks):
    with path.open(newline="") as stream:
        reader = csv.DictReader(stream)
        if reader.fieldnames != ["tasks", "pair", "observer", "elapsed_ns"]:
            raise ValueError(f"Invalid timing columns in {path}")
        rows = list(reader)

    if len(rows) != 2 * PAIRS:
        raise ValueError(f"Expected {PAIRS} complete pairs in {path}")
    point, batch = [], []
    for pair in range(1, PAIRS + 1):
        measured = rows[2 * (pair - 1):2 * pair]
        order = ("point", "batch") if pair % 2 else ("batch", "point")
        if tuple(row["observer"] for row in measured) != order or any(
                int(row["tasks"]) != tasks or int(row["pair"]) != pair for row in measured):
            raise ValueError(f"Unexpected matched order in {path} pair {pair}")
        elapsed = {row["observer"]: int(row["elapsed_ns"]) for row in measured}
        if min(elapsed.values()) <= 0:
            raise ValueError(f"Invalid elapsed time in {path} pair {pair}")
        point.append(elapsed["point"])
        batch.append(elapsed["batch"])

    return {
        "tasks": tasks, "pairs": PAIRS, "samples_sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "point_p50_ns": median(point), "batch_p50_ns": median(batch),
        "point_p99_ns": sorted(point)[ceil(0.99 * PAIRS) - 1],
        "batch_p99_ns": sorted(batch)[ceil(0.99 * PAIRS) - 1],
        "median_paired_batch_change_pct": median(100.0 * (b / p - 1) for p, b in zip(point, batch)),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("timings", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    rows = [summarize(options.timings / f"tasks-{tasks}.stdout.csv", tasks) for tasks in TASK_COUNTS]
    options.output.write_text(json.dumps(rows, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
