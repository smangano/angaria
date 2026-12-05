#!/usr/bin/env python3
"""Estimate a lower bound on the later messages queued at each delivery."""

import argparse
from bisect import bisect_left
import json
from pathlib import Path
import statistics
import tempfile

import ephemeral_queue_study as study
import source_selection_study as source


def inspect(cohort):
    manifest = source.load_json((cohort / "manifest.json").read_text())
    values = {}
    for request in manifest["attempts"]:
        if request["payload"] != 1024 or request["profile"] == "nanomsg":
            continue
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        archive = cohort / name
        source.require(source.sha256(archive) == manifest["raw_sha256"][name], "Raw attempt checksum differs")
        with tempfile.TemporaryDirectory(prefix="angaria-ephemeral-backlog-") as target:
            directory = Path(target)
            source.extract_attempt(archive, directory)
            study.inspect_attempt(directory, manifest, request)
            sent = [row[4] for row in source.read_samples(directory / "producer-0.samples.bin")]
            source.require(sent == sorted(sent), "Serial send return times are out of order")
            warmup = study.workload(manifest["options"], request)["warmup"]
            rows = source.read_samples(directory / "consumer.samples.bin")[warmup:]
            # Equal timestamps cannot establish an order within the clock tick.
            later = [max(0, bisect_left(sent, row[3]) - row[1]) for row in rows]
        p99 = source.quantiles(later)["p99_ns"]  # The shared quantile helper also accepts integer counts.
        values.setdefault(request["profile"], []).append(p99)
    return {name: dict(attempt_p99=counts, median_p99=statistics.median(counts)) for name, counts in values.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("roots", nargs=2, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    results = {root.name: {cohort: inspect(root / cohort) for cohort in ("comparison", "wide-paced")}
               for root in args.roots}
    args.output.write_text(json.dumps(results, indent=2, sort_keys=True) + "\n")


if __name__ == "__main__":
    main()
