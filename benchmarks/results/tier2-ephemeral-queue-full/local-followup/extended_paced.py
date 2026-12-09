"""Repeat only the original 100,000/s paced workload with 262,144 messages."""
from pathlib import Path
import sys

sys.path.insert(0, str(Path.cwd() / "benchmarks"))
import tier2_transport_ab as matched

original_plan = matched.plan


def paced_plan(study):
    requests = []
    for request in original_plan(study):
        if request["case"] != "paced100k":
            continue
        dimensions = dict(request["dimensions"], messages=262144)
        requests.append(dict(request, attempt=len(requests) + 1, dimensions=dimensions))
    return requests


if __name__ == "__main__":
    matched.plan = paced_plan
    matched.main()
