"""Validate ordered replay samples and summarize the four timed operations."""

import argparse
import csv
import hashlib
import json
from math import ceil
from pathlib import Path
from statistics import median


PAIRS = 60
OPERATIONS = ("full-archive-replay", "targeted-replay", "producer-status", "queue-pressure")


def summarize(samples):
    with samples.open(newline="") as source:
        reader = csv.DictReader(source)
        if reader.fieldnames != ["pair", "operation", "elapsed_ns"]:
            raise ValueError(f"Invalid timing columns in {samples}")
        rows = list(reader)
    if len(rows) != 4 * PAIRS:
        raise ValueError(f"Expected {PAIRS} complete groups in {samples}")

    elapsed = {name: [] for name in OPERATIONS}
    for pair in range(1, PAIRS + 1):
        group = rows[4 * (pair - 1):4 * pair]
        order = OPERATIONS if pair % 2 else (OPERATIONS[1], OPERATIONS[0], *OPERATIONS[2:])
        if tuple(row["operation"] for row in group) != order or any(int(row["pair"]) != pair for row in group):
            raise ValueError(f"Unexpected order in {samples} group {pair}")
        for row in group:
            duration = int(row["elapsed_ns"])
            if duration <= 0:
                raise ValueError(f"Invalid duration in {samples} group {pair}")
            elapsed[row["operation"]].append(duration)

    return {
        "pairs": PAIRS,
        "samples_sha256": hashlib.sha256(samples.read_bytes()).hexdigest(),
        "operations": {
            operation: {"p50_ns": median(values), "p95_ns": sorted(values)[ceil(PAIRS * 0.95) - 1]}
            for operation, values in elapsed.items()
        },
        "median_paired_targeted_change_pct": median(
            100 * (targeted / full - 1)
            for full, targeted in zip(elapsed[OPERATIONS[0]], elapsed[OPERATIONS[1]])
        ),
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("samples", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    options.output.write_text(json.dumps(summarize(options.samples), indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
