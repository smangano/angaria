#!/usr/bin/env python3
"""Repeat the 64-credit Neo comparison and hold offer rate at 500k/s."""
from pathlib import Path
import sys

import ordinary


setup_ordinary = ordinary.setup
FIXED_RATE = "paced-500k-credit-64"


def setup(root):
    sys.path.insert(0, str(root / "benchmarks"))
    import ownership_performance as paired

    original_plan = paired.qualification.plan

    def plan(smoke, runtime):
        cases, attempts = original_plan(smoke, runtime)
        cases[FIXED_RATE] = dict(cases["credit-64"], interval_ns=2_000)
        attempts.extend(dict(request, case=FIXED_RATE) for request in tuple(attempts)
                        if request["case"] == "credit-64")
        return cases, attempts

    paired.qualification.plan = plan
    return setup_ordinary(root)


if __name__ == "__main__":
    ordinary.SUITE = "paired-milestone-8-neo-followup"
    ordinary.PRESET = "m86-neo-followup"
    ordinary.CASES = ("credit-64", FIXED_RATE)
    ordinary.DRIVER = Path(__file__).resolve()
    ordinary.setup = setup
    ordinary.main()
