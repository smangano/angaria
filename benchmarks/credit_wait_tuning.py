"""Matched controls for the owning result and bounded producer wait costs."""

import argparse
import json
from pathlib import Path

import source_selection_study as source


PAIRED_METRICS = (
    "completed_messages_per_second",
    "delivery_p99_ns",
    "acknowledgment_p99_ns",
    "producer_accepted_messages_per_second",
    "producer_cpu_ns_per_publication",
    "producer_send_call_p50_ns",
    "producer_send_call_p99_ns",
    "application_queue_full_retries",
    "proven_credit_waits",
)


def plan(options):
    smoke = options["smoke"]
    messages = 64 if smoke else 16384
    common = dict(inputs=1, layout="distinct", payload_bytes=64, messages=messages,
                  warmup=16 if smoke else 1024, budget_ms=60000)
    cases = {
        "ordinary-direct-required": dict(kind="direct", values=dict(common, ring_slots=64)),
        "sustained-64-credit": dict(kind="credit", values=dict(common, ring_slots=64)),
        "sustained-high-credit-none": dict(kind="credit", values=dict(common, ring_slots=messages)),
    }
    profiles = "rr-none", "rr-required"
    revision_names = "baseline", "candidate"
    send_methods = "retry", "owning-retry", "native"

    def lanes(backend, methods, selected_profiles):
        return [(revision, backend, method, profile) for profile in selected_profiles
                for method in methods for revision in revision_names]

    controls = {
        "ordinary-direct-required": lanes("spin", ("immediate",), ("rr-required",)),
        "sustained-64-credit": lanes("spin", send_methods, profiles),
        # The warmup is drained before timing. A credit for every measured
        # send excludes QueueFull even when the producer gets far ahead.
        "sustained-high-credit-none": lanes("spin", send_methods, ("rr-none",)),
    }
    if options["eventfd"]:
        controls["sustained-64-credit"] += lanes("eventfd", ("retry", "native"), profiles)
    attempts = []
    for round_index in range(options["rounds"]):
        case_names = list(cases)
        if round_index % 2:
            case_names.reverse()
        for name in case_names:
            choices = controls[name]
            if round_index % 2:
                choices = choices[::-1]
            offset = (round_index // 2 + list(cases).index(name)) % len(choices)
            for position, (revision, backend, method, profile) in enumerate(choices[offset:] + choices[:offset], 1):
                attempts.append(dict(attempt=len(attempts) + 1, round=round_index + 1, position=position,
                                     case=name, revision=revision, backend=backend, method=method, profile=profile))
    return cases, attempts


def producer_metrics(directory, case, done):
    """Measure the sender even in a cohort limited by consumer throughput."""
    count = done["measured_count"]
    duration = done["phase_end_ns"] - done["phase_start_ns"]
    metrics = dict(producer_accepted_messages_per_second=count * 1_000_000_000 / duration,
                   producer_cpu_ns_per_publication=(done["user_ns"] + done["system_ns"]) / count)
    if "send_wait" in case:
        rows = source.read_samples(directory / "producer-0.samples.bin")
        calls = [row for row in rows if row[1] > case["warmup"]]
        source.require(len(calls) == count, "Sender cost sample count differs")
        if case["ring_slots"] == case["messages"]:
            source.require(all(row[8] == 0 for row in calls), "High-credit control hit QueueFull")
        measured = source.quantiles([row[4] - row[11] for row in calls])
        metrics["producer_send_call_p50_ns"] = measured["p50_ns"]
        if "p99_ns" in measured:
            metrics["producer_send_call_p99_ns"] = measured["p99_ns"]
    return metrics


def paired(reports):
    from credit_wait_study import spread

    fields = "revision", "backend", "method", "profile"
    groups = {}
    for report in reports:
        request = report["request"]
        key = request["case"], *(request[field] for field in fields)
        groups.setdefault(key, {})[request["round"]] = report["metrics"]
    result = {}
    for key, rounds in sorted(groups.items()):
        case, revision, backend, method, profile = key
        controls = []
        if revision == "candidate":
            controls.append((case, "baseline", backend, method, profile))
        if method in ("owning-retry", "native"):
            controls.append((case, revision, backend, "retry", profile))
        if method == "native":
            controls.append((case, revision, backend, "owning-retry", profile))
        for control in controls:
            if control not in groups:
                continue
            matched = groups[control]
            source.require(matched.keys() == rounds.keys(), "Paired tuning round population differs")
            metrics = {}
            for field in PAIRED_METRICS:
                if any(field not in entry or entry[field] is None for entry in (*rounds.values(), *matched.values())):
                    continue
                baseline = [matched[index][field] for index in sorted(rounds)]
                candidate = [rounds[index][field] for index in sorted(rounds)]
                values = dict(control=spread(baseline), measured=spread(candidate),
                              paired_delta=spread([after - before for before, after in zip(baseline, candidate)]))
                if all(baseline):
                    changes = [100 * (after / before - 1) for before, after in zip(baseline, candidate)]
                    values["paired_change_percent"] = spread(changes)
                metrics[field] = values
            result.setdefault(case, []).append(
                dict(control=" ".join(control[1:]), measured=" ".join(key[1:]), rounds=len(rounds), metrics=metrics))
    return result


def main():
    import credit_wait_study as study

    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("raw_cohort", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    manifest = source.load_json((args.raw_cohort / "manifest.json").read_text())
    source.require(manifest["options"].get("tuning") is True, "Expected a tuning cohort")
    study.verify(args.raw_cohort)
    reports = [json.loads(line) for line in (args.raw_cohort / "reports.jsonl").read_text().splitlines()]
    source.write_json(args.output, paired(reports))


if __name__ == "__main__":
    main()
