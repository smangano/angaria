#!/usr/bin/env python3
"""Paired per-packet work study. Verify restored raw cohorts with verify DIRECTORY."""
import argparse
from bisect import bisect_right
import itertools
import math
from pathlib import Path
import re
import statistics
import sys
import traceback

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[2]))
import matched_input_study as matched
import loss_study as loss

CASES = ("fixed-64", "mixed-64-to-1024")
PROFILES = ("recover-none", "recover-required", "nanomsg")
FORMAT = "angaria-benchmark-overhead-v1"
require = loss.require


def read(path):
    return loss.load_json(path.read_text())


def plan(settings):
    result = []
    cells = list(itertools.product(settings["cases"], settings["credits"], settings["intervals_ns"], settings["profiles"]))
    for round_index in range(settings["rounds"]):
        shift = round_index % len(cells)
        for case, credit, interval, profile in cells[shift:] + cells[:shift]:
            reverse = (round_index + cells.index((case, credit, interval, profile))) % 2
            for arm in (("B", "A") if reverse else ("A", "B")):
                result.append(dict(attempt=len(result)+1, round=round_index+1, case=case, credit=credit,
                                   interval_ns=interval, profile=profile, arm=arm,
                                   payload_work="legacy" if arm == "A" or settings["aa"] else "precomputed"))
                if settings.get("compare_start"):
                    result[-1].update(payload_work="precomputed", start_wait="sleep" if arm == "A" else "spin")
    return result


def workload(settings, trial):
    case = dict(inputs=1, ring_slots=trial["credit"], consumer_delay_ms=0, budget_ms=60000,
                nanomsg_topology="separate", messages=settings["messages"], warmup=settings["warmup"],
                payload_bytes=64, interval_ns=trial["interval_ns"], payload_work=trial["payload_work"])
    if trial["case"] == "mixed-64-to-1024":
        case.update(payload_bytes=1024, payload_schedule="mixed")
    if "start_wait" in trial:
        case["start_wait"] = trial["start_wait"]
    return case


def analyze(directory, manifest, trial):
    settings = manifest["settings"]
    case = workload(settings, trial)
    result = matched.validate_reliable_attempt(directory, trial, case, manifest["version"], manifest["binary"])
    require(read(directory / "affinity.json")["requested"] == settings["cpu_pair"], "Wrong CPU pair")
    for role in ("setup", "producer", "consumer"):
        require((directory / (role + ".stderr.txt")).read_bytes() == b"", role + " emitted stderr")
    for role in ("producer", "consumer"):
        ready = loss.load_json((directory / (role + ".stdout.txt")).read_text().splitlines()[0])
        require(ready.get("payload_work", "legacy") == trial["payload_work"] and
                ready.get("interval_ns", 0) == trial["interval_ns"], "READY mode/schedule differs")
        require(ready.get("start_wait", "sleep") == trial.get("start_wait", "sleep"), "READY start wait differs")
    done = read(directory / "done.json")
    t0 = done["producer"]["t0_ns"]
    warmup = case["warmup"]
    interval = case["interval_ns"]
    accepted = loss.raw_rows(directory / "producer.bin")
    received = loss.raw_rows(directory / "consumer.bin")
    # A receive can release credit before its observation stamp. At most one
    # receive is in flight here. The preceding delivery (and its ACK in
    # Required mode) must have finished before that receive can give credit.
    if trial["profile"] != "nanomsg":
        capacity = case["ring_slots"]
        completed_column = 6 if trial["profile"] == "recover-required" else 5
        for index in range(capacity + 1, len(accepted)):
            previous = received[index - capacity - 1]
            require(previous[completed_column] <= accepted[index][5], "Accepted publication exceeds transport credit")
    produced = accepted[warmup:]
    consumed = received[warmup:]
    # Count send returns whose corresponding receive has yet to be observed.
    # Same-tick observations count as complete. This is an application-level
    # timestamp reconstruction, not a sample of the live mapped credit word.
    observations = [row[5] for row in consumed]
    result["accepted_unobserved_max"] = max(max(0, i - bisect_right(observations, row[5]))
                                            for i, row in enumerate(produced, 1))
    result.update(producer_retries=sum(row[10] for row in produced),
                  consumer_empty_polls=sum(row[11] for row in consumed))
    if interval:
        scheduled = [t0 + i * interval for i in range(len(produced))]
        lateness = [row[4] - target for row, target in zip(produced, scheduled)]
        require(min(lateness) >= 0, "Producer started before its absolute offer time")
        result["offer_lateness"] = loss.loss_quantiles(lateness)
        result["scheduled_delivery_latency"] = loss.loss_quantiles([r[5]-s for r, s in zip(consumed, scheduled)])
        if trial["profile"] == "recover-required":
            result["scheduled_ack_latency"] = loss.loss_quantiles([r[6]-s for r, s in zip(consumed, scheduled)])
    return result


def attempt_dir(root, trial):
    return root / ("attempt-%05d" % trial["attempt"])


def collect(opts):
    require(re.fullmatch(r"[0-9a-f]{40}", opts.source_commit), "Expected a full benchmark source commit")
    root = opts.directory.resolve()
    root.mkdir()
    keys = ("cases", "credits", "intervals_ns", "profiles", "rounds", "messages", "warmup", "aa", "cpu_pair")
    settings = {k: getattr(opts, k) for k in keys}
    if opts.compare_start:
        require(not opts.aa and min(opts.intervals_ns) > 0, "Start-wait comparison requires paced A/B runs")
        settings["compare_start"] = True
    require(1 <= opts.rounds <= 100 and 0 < opts.messages <= 1048576 and 0 <= opts.warmup <= 8192,
            "Invalid study size")
    for key in ("cases", "profiles", "credits", "intervals_ns"):
        require(len(set(settings[key])) == len(settings[key]), "Repeated " + key)
    require(all(1 <= n <= 65536 for n in opts.credits) and min(opts.intervals_ns) >= 0, "Invalid credits or pace")
    binary = opts.binary.resolve(strict=True)
    manifest = dict(format=FORMAT, settings=settings, host_label=opts.host_label, source_commit=opts.source_commit,
                    version=(binary.parent / "VERSION").read_text().strip(), binary=str(binary),
                    binary_sha256=loss.sha256(binary), worker_source_sha256=loss.sha256(loss.ROOT / "benchmarks/loss_comparison.cpp"))
    loss.write_json(root / "manifest.json", manifest)
    reports = []
    for trial in plan(settings):
        directory = attempt_dir(root, trial)
        directory.mkdir()
        loss.write_json(directory / "request.json", trial)
        try:
            loss.execute(binary, trial, workload(settings, trial), directory, 90, 100, settings["cpu_pair"])
            reports.append(analyze(directory, manifest, trial))
        except BaseException:
            (directory / "failure.txt").write_text(traceback.format_exc())
            raise
    loss.write_json(root / "summary.json", reports)


def verify(root):
    manifest = read(root / "manifest.json")
    require(manifest["format"] == FORMAT, "Unknown study format")
    trials = plan(manifest["settings"])
    require(set(root.glob("attempt-*")) == {attempt_dir(root, t) for t in trials}, "Attempt population differs")
    reports = []
    for trial in trials:
        directory = attempt_dir(root, trial)
        require(read(directory / "request.json") == trial, "Attempt differs from paired plan")
        reports.append(analyze(directory, manifest, trial))
    require(read(root / "summary.json") == reports, "Summary differs from restored raw evidence")
    return reports


def rates(opts):
    # Reuse the saturation cohort's validated report to avoid rehashing every
    # legacy packet four times per host. Independent strict verification reruns
    # all packet checks from the archived raw data.
    manifest = read(opts.directory / "manifest.json")
    require(manifest["format"] == FORMAT and not manifest["settings"]["aa"], "Expected A/B saturation cohort")
    require(manifest["settings"]["intervals_ns"] == [0], "Calibration requires saturation")
    groups = {}
    reports = read(opts.directory / "summary.json")
    require([r["request"] for r in reports] == plan(manifest["settings"]), "Incomplete calibration")
    for r in reports:
        t = r["request"]
        if t["case"] == opts.case and t["credit"] == opts.credits:
            groups.setdefault((t["profile"], t["arm"]), []).append(r["pair_delivered_per_second"])
    require(groups and all(0 < p <= 100 for p in opts.percent), "Invalid calibration selection")
    capacity = min(statistics.median(values) for values in groups.values())
    print(" ".join(str(math.ceil(1e11/(capacity*p))) for p in opts.percent))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    c = sub.add_parser("collect")
    c.add_argument("binary", type=Path)
    c.add_argument("directory", type=Path)
    c.add_argument("--host-label", required=True)
    c.add_argument("--source-commit", required=True)
    c.add_argument("--cases", nargs="+", choices=CASES, default=list(CASES))
    c.add_argument("--profiles", nargs="+", choices=PROFILES, default=list(PROFILES))
    c.add_argument("--aa", action="store_true")
    c.add_argument("--compare-start", action="store_true",
                   help="Pair a sleeping and spinning start barrier with precomputed payload work in both arms")
    c.add_argument("--cpu-pair", type=int, nargs=2)
    for key, default in (("credits", [64]), ("intervals-ns", [0])):
        c.add_argument("--" + key, nargs="+", type=int, default=default)
    for key, default in (("rounds", 4), ("messages", 8192), ("warmup", 512)):
        c.add_argument("--" + key, type=int, default=default)
    v = sub.add_parser("verify")
    v.add_argument("directory", type=Path)
    r = sub.add_parser("rates")
    r.add_argument("directory", type=Path)
    r.add_argument("--case", choices=CASES, required=True)
    r.add_argument("--credits", type=int, required=True)
    r.add_argument("--percent", nargs="+", type=int, required=True)
    opts = parser.parse_args()
    if opts.action == "collect":
        collect(opts)
    elif opts.action == "verify":
        print("Verified", len(verify(opts.directory)), "attempts")
    else:
        rates(opts)


if __name__ == "__main__":
    main()
