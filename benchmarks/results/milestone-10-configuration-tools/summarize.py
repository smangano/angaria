"""Verify round order and summarize the configuration tool samples."""

import argparse
import csv
import hashlib
import json
from math import ceil
from pathlib import Path
from statistics import median


OPERATIONS = ("validate", "json", "xml", "yaml")
ROUNDS = 32


def summarize(samples):
    with samples.open(newline="") as source:
        reader = csv.DictReader(source)
        if reader.fieldnames != ["round", "operation", "elapsed_ns"]:
            raise ValueError("Unexpected CSV columns")
        rows = list(reader)

    if len(rows) != ROUNDS * len(OPERATIONS):
        raise ValueError(f"Expected {ROUNDS} complete matched rounds")
    times = {operation: [] for operation in OPERATIONS}
    width = len(OPERATIONS)
    for round_ in range(1, ROUNDS + 1):
        group = rows[(round_ - 1) * width:round_ * width]
        rotation = round_ % width
        order = OPERATIONS[rotation:] + OPERATIONS[:rotation]
        if tuple(entry["operation"] for entry in group) != order or any(
                int(entry["round"]) != round_ for entry in group):
            raise ValueError(f"Unexpected order in round {round_}")
        for entry in group:
            elapsed = int(entry["elapsed_ns"])
            if elapsed <= 0:
                raise ValueError(f"Invalid duration in round {round_}")
            times[entry["operation"]].append(elapsed)
    return {
        "rounds": ROUNDS,
        "samples_sha256": hashlib.sha256(samples.read_bytes()).hexdigest(),
        "operations": {operation: {"p50_ns": median(values),
                                   "p95_ns": sorted(values)[ceil(0.95 * ROUNDS) - 1]}
                       for operation, values in times.items()},
    }


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("samples", type=Path)
    parser.add_argument("output", type=Path)
    options = parser.parse_args()
    result = summarize(options.samples)
    options.output.write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
