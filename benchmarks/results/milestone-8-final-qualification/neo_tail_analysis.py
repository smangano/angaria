#!/usr/bin/env python3
"""Reconstruct ordinary direct-send tails and backlog from matched raw archives."""
import argparse
from bisect import bisect_left
from collections import defaultdict
import json
from pathlib import Path
from statistics import median
import sys
from tempfile import TemporaryDirectory

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))

from end_to_end_validation import sample_rows
from run_end_to_end import extract, load_json, validate_evidence
from run_ipc_comparison import check, sha256


SUITES = ("paired-milestone-8-final-ordinary", "paired-milestone-8-neo-followup")
PROFILES = ("public-send-recorded", "public-send-acknowledged", "nanomsg")
REVISIONS = ("base", "head")


def nearest_rank(samples, percentile):
    return sorted(samples)[(len(samples) * percentile + 99) // 100 - 1]


def split_tail(directory, evidence, result):
    reports = evidence["reports"]
    sent = list(sample_rows(directory, "producer", reports["producer"], result["accepted"]))
    received = list(sample_rows(directory, "consumer", reports["consumer"], result["delivered"]))
    check(len(sent) == len(received), "Unequal producer/consumer sample populations")
    send_returns = [row[3] for row in sent]
    check(all(before <= after for before, after in zip(send_returns, send_returns[1:])),
          "Producer send-return clocks are out of sequence")
    warmup = result["warmup_messages"]
    samples = []
    for index in range(warmup, len(sent)):
        _, _, offered, send_return, *_ = sent[index]
        _, _, _, arrived, verified, *_ = received[index]
        # The binary format retains send and receive return clocks. A
        # nonpositive split is possible if the receiver returns before send
        # returns. Strictly earlier returns avoid assigning order within a tie.
        later_sends = max(0, bisect_left(send_returns, arrived) - index - 1)
        samples.append((arrived - offered, send_return - offered, arrived - send_return,
                        later_sends, verified - arrived))
    check(len(samples) == result["measured_count"], "Wrong measured sample population")

    names = ("offer_to_delivery_ns", "offer_to_send_return_ns", "send_return_to_delivery_ns",
             "later_sends_returned_count", "delivery_to_verified_ns")
    metrics = {}
    for name, values in zip(names, zip(*samples)):
        metrics[name + "_p50"] = nearest_rank(values, 50)
        metrics[name + "_p99"] = nearest_rank(values, 99)
    delivery_p99 = metrics["offer_to_delivery_ns_p99"]
    check(delivery_p99 == result["metrics"]["logical_start_to_delivery_ns"]["p99_ns"],
          "Delivery tail differs from the strict original reconstruction")
    tail = [row for row in samples if row[0] >= delivery_p99]
    metrics["delivery_tail_rows"] = len(tail)
    for name, values in zip(names[1:], list(zip(*tail))[1:]):
        metrics["delivery_tail_" + name + "_p50"] = nearest_rank(values, 50)
    if "scheduled_to_delivery_ns" in result["metrics"]:
        scheduled = result["metrics"]["scheduled_to_delivery_ns"]
        metrics["scheduled_to_delivery_ns_p50"] = scheduled["p50_ns"]
        metrics["scheduled_to_delivery_ns_p99"] = scheduled["p99_ns"]
        metrics["producer_schedule_lag_ns_p99"] = result["metrics"]["producer_schedule_lag_ns"]["p99_ns"]

    counters = result["counters"]
    metrics.update(
        producer_backpressure_count=counters["producer"]["measured_backpressure_count"],
        producer_credit_waits=counters["producer"]["measured_credit_waits"],
        consumer_receive_timeouts=counters["consumer"]["measured_receive_timeouts"],
        completed_messages_per_second=result["rates"]["measured_completed_per_second"],
        scheduled_cohort_completed_per_second=result["rates"]["bounded_cohort_completed_per_second"],
        producer_active_cpu_ns_per_publication=result["resources"]["producer"]["active_cpu_ns_per_publication"],
        consumer_active_cpu_ns_per_publication=result["resources"]["consumer"]["active_cpu_ns_per_publication"],
    )
    return metrics


def pair_summary(rows):
    groups = defaultdict(lambda: defaultdict(dict))
    for row in rows:
        group = groups[(row["case"], row["profile"])]
        pair = group[row["pair"]]
        check(row["revision"] not in pair, "Duplicate revision in a matched pair")
        pair[row["revision"]] = row

    summaries = []
    for (case, profile), pairs in sorted(groups.items()):
        for pair in pairs.values():
            check(set(pair) == set(REVISIONS) and pair["base"]["round"] == pair["head"]["round"],
                  "Unmatched or different-round comparison")
        pairs_by_round = sorted(pairs.values(), key=lambda pair: pair["base"]["round"])
        check([pair["base"]["round"] for pair in pairs_by_round] == list(range(1, 7)), "Expected six matched rounds")
        first = pairs_by_round[0]["base"]["metrics"]
        comparison = {}
        for metric in first:
            base = [pair["base"]["metrics"][metric] for pair in pairs_by_round]
            head = [pair["head"]["metrics"][metric] for pair in pairs_by_round]
            absolute = [after - before for before, after in zip(base, head)]
            defined_percent = [(after / before - 1) * 100 for before, after in zip(base, head) if before > 0]
            all_percent_defined = len(defined_percent) == len(base)
            comparison[metric] = dict(
                base_attempts=base, head_attempts=head, base_median=median(base), head_median=median(head),
                paired_absolute_median=median(absolute), paired_absolute_min=min(absolute),
                paired_absolute_max=max(absolute), paired_percent_median=median(defined_percent) if all_percent_defined else None,
                paired_percent_min=min(defined_percent) if all_percent_defined else None,
                paired_percent_max=max(defined_percent) if all_percent_defined else None,
                paired_percent_defined=len(defined_percent),
            )
        summaries.append(dict(case=case, profile=profile, metrics=comparison))
    return summaries


def analyze(directory, selected_cases, selected_profiles):
    manifest = load_json((directory / "manifest.json").read_text())
    check(manifest["format"] == 1 and manifest["suite"] in SUITES and manifest["complete"] and not manifest["failures"],
          "Expected a complete Milestone 8 ordinary comparison")
    check(set(manifest["revisions"]) == set(REVISIONS), "Expected base/head manifests")
    planned = manifest["attempts"]
    retained = [load_json(line) for line in (directory / "reports.jsonl").read_text().splitlines()]
    check(len(planned) == len(retained), "Missing or extra original attempts")
    expected = [f"raw/attempt-{number:04d}.tar.gz" for number in range(1, len(planned) + 1)]
    check(set(manifest["raw_sha256"]) == set(expected), "Original attempt roster differs")
    cases = selected_cases or set(manifest["cases"])
    check(cases <= set(manifest["cases"]), "Requested case is absent from " + str(directory))
    rows = []
    for number, (request, report, relative) in enumerate(zip(planned, retained, expected), start=1):
        check(request["attempt"] == number and report["artifact"] == relative and
              all(report.get(key) == value for key, value in request.items()), "Original attempt identity differs")
        case, profile, revision = (request[key] for key in ("case", "profile", "revision"))
        if case not in cases or profile not in selected_profiles:
            continue
        archive = directory / relative
        check(not archive.is_symlink() and sha256(archive) == manifest["raw_sha256"][relative],
              "Original attempt archive SHA-256 differs: " + str(archive))
        with TemporaryDirectory(prefix="angaria-tail-") as temporary:
            raw = Path(temporary)
            extract(archive, raw)
            evidence = load_json((raw / "evidence.json").read_text())
            derived = validate_evidence(raw, profile, manifest["cases"][case], evidence,
                                        manifest["revisions"][revision]["source"]["version"], manifest["dependency"])
            strict = dict(request, artifact=relative, **derived)
            check(json.dumps(strict, sort_keys=True, allow_nan=False) == json.dumps(report, sort_keys=True, allow_nan=False),
                  "Retained attempt report differs from strict raw reconstruction")
            rows.append(dict(request, artifact=relative, metrics=split_tail(raw, evidence, derived)))
    check({(row["case"], row["profile"]) for row in rows} ==
          {(case, profile) for case in cases for profile in selected_profiles}, "Missing selected case/profile pair")
    return dict(
        collection=directory.name, suite=manifest["suite"], host=manifest["host_label"],
        revisions={name: {key: manifest["revisions"][name]["source"][key] for key in ("commit", "version")}
                   for name in REVISIONS},
        cases={name: manifest["cases"][name] for name in sorted(cases)},
        attempts=rows, comparisons=pair_summary(rows),
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("ordinary", type=Path, nargs="+")
    parser.add_argument("--case", action="append", help="Analyze this case; repeat for multiple cases")
    parser.add_argument("--profile", action="append", choices=PROFILES, help="Analyze this profile; repeat to select several")
    parser.add_argument("--output", type=Path, help="Write results here instead of stdout")
    options = parser.parse_args()
    result = dict(
        method={
            "percentiles": "Nearest-rank within each attempt; compare medians and matched differences across rounds.",
            "paired_percent": "Report relative differences only when all base rounds have positive denominators.",
            "send_return_to_delivery": "Signed receive-return minus send-return; a send can return after the receive.",
            "backlog": "Later sequenced sends that returned strictly before this receive returned. A lower bound on "
                       "later accepted sends observed by delivery, with no ordering claimed within a clock tick.",
            "tail": "Messages at or above the attempt's offer-to-delivery p99, including timestamp ties.",
            "cpu": "Per-role active process CPU per measured publication from the original worker reports.",
            "backpressure": "Producer QueueFull observations in Angaria and socket backpressure observations in nanomsg.",
            "receive": "Binary samples do not record receive-call entry; the post-send interval includes any Queue "
                       "wait, scheduling and receive API work.",
        },
        cohorts=[analyze(path, set(options.case or []), set(options.profile or PROFILES)) for path in options.ordinary],
    )
    rendered = json.dumps(result, indent=2, sort_keys=True, allow_nan=False) + "\n"
    if options.output is None:
        print(rendered, end="")
    else:
        with options.output.open("x", encoding="utf-8") as stream:
            stream.write(rendered)


if __name__ == "__main__":
    main()
