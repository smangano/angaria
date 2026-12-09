"""Repeat only the original 64-slot unpaced workload with 262,144 messages."""
from extended_paced import matched, original_plan


def unpaced_plan(study):
    requests = []
    for request in original_plan(study):
        if request["case"] != "depth64":
            continue
        dimensions = dict(request["dimensions"], messages=262144)
        requests.append(dict(request, attempt=len(requests) + 1, dimensions=dimensions))
    return requests


if __name__ == "__main__":
    matched.plan = unpaced_plan
    matched.main()
