"""Collect the unchanged-cut Source study with the existing public IPC worker."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

SHARED = Path(__file__).resolve().parent.with_name("shared-log-receive")
spec = spec_from_file_location("shared_log_collect", SHARED / "collect.py")
shared = module_from_spec(spec)
spec.loader.exec_module(shared)
case, cpus, source = shared.case, shared.cpus, shared.source


CASES = (
    ("distinct-1", 1, "distinct", 1),
    ("distinct-2-skewed", 2, "distinct", 64),
    ("distinct-8-skewed", 8, "distinct", 64),
    ("distinct-8", 8, "distinct", 1),
    ("shared-8-skewed", 8, "shared", 64),
)


def plan(cohort):
    original = shared.CASES
    try:
        if cohort == "control":
            cases = (CASES[1], CASES[3], CASES[4], CASES[0], CASES[2])
        elif cohort == "smoke":
            cases = (*CASES[:2], CASES[3], CASES[4], CASES[2])
        else:
            cases = CASES
        shared.CASES = cases
        return original_plan(cohort)
    finally:
        shared.CASES = original


original_plan = shared.plan

if __name__ == "__main__":
    shared.plan = plan
    shared.main()
