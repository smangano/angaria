#!/usr/bin/env python3
"""Verify the matched Neo pressure confirmation from the original events and samples."""

import argparse
import json
from pathlib import Path
import sys

from summarize import REVISIONS


PLAN = ("base", "head", "head", "base", "base", "head")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--head-root", type=Path, required=True)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    sys.path.insert(0, str(options.head_root / "benchmarks/results/milestone-8-final-qualification"))
    from verify_qualification import composed_attempt, distribution, require

    evidence = options.evidence
    for side, pin in REVISIONS.items():
        require((evidence / f"{side}.commit").read_text().strip() == pin["commit"],
                f"Unexpected {side} source pin")
    require(tuple((evidence / "plan.txt").read_text().splitlines()) == PLAN, "Attempt plan differs")
    results = {"base": [], "head": []}
    for index, side in enumerate(PLAN, 1):
        tag = f"{index:02d}-{side}"
        require("pressure verified 16384 fresh orders and retained replay" in
                (evidence / f"{tag}.log").read_text().splitlines(), f"{tag}: missing success record")
        results[side].append(composed_attempt(evidence / tag, "pressure"))
    result = {side: {metric: distribution([run[metric] for run in runs]) for metric in runs[0]}
              for side, runs in results.items()}
    with options.output.open("x") as stream:
        json.dump({"attempts": len(PLAN), "revisions": REVISIONS, "results": result},
                  stream, sort_keys=True, indent=2, allow_nan=False)
        stream.write("\n")
    print("Verified all six Neo pressure attempts")


if __name__ == "__main__":
    main()
