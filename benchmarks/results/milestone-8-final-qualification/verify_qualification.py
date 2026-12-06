#!/usr/bin/env python3
"""Reconstruct native qualification metrics from the retained original samples."""
import argparse
import csv
import json
from math import ceil
from pathlib import Path
from statistics import median
import struct
import xml.etree.ElementTree as ElementTree

import ordinary


PLAN = ("control", "pressure", "pressure", "control") * 3
BASE = "055c4ea7602281168ba25919fc3afa70729aff90"
PROFILES = {
    "public-send-recorded": "Angaria None",
    "public-send-acknowledged": "Angaria Required",
    "nanomsg": "nanomsg 1.3.0",
}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def distribution(values):
    return {"median": median(values), "min": min(values), "max": max(values),
            "attempt_values": values}


def paired_percent(before, after):
    return distribution([(head / base - 1) * 100 for base, head in zip(before, after, strict=True)])


def ordinary_results(paired, output, source_pin):
    reports, manifest = paired.reconstruct(output)
    runner = manifest["runner_source"]
    archived = runner["driver"]
    require(archived["archive_path"] == ordinary.DRIVER.name and
            archived["sha256"] == paired.ipc.sha256(ordinary.DRIVER) ==
            paired.ipc.sha256(output / ordinary.DRIVER.name),
            f"{output}: retained ordinary driver differs")
    for name in (*paired.INPUTS, *paired.qualification.SCRIPT_INPUTS):
        require(runner["sha256"][name] == paired.ipc.sha256(paired.ROOT / name),
                f"{output}: use the pinned replay source for {name}")
    summary = paired.verify_summary(output, reports, manifest, required=True)
    require(summary["attempts"] == 36, "All 36 ordinary attempts must verify")
    for revision, pin, version in (("base", BASE, "0.6.8"), ("head", source_pin, "0.8.6")):
        source = manifest["revisions"][revision]["source"]
        require(source["commit"] == pin and source["version"] == version,
                f"{output}: unexpected {revision} source")
    keys = {"completed_rate": "completed_per_second", "delivery_p99": "delivery_p99_ns",
            "ack_p99": "ack_p99_ns", "cpu_inclusive": "cpu_ns_per_message"}
    profiles = {}
    changes = {}
    for profile in PROFILES:
        profiles[profile] = {"label": PROFILES[profile]}
        for revision in ("base", "head"):
            profiles[profile][revision] = {
                keys[row["metric"]]: distribution(row["attempt_values"])
                for row in summary["rows"] if row["revision"] == revision
                and row["profile"] == profile and row["metric"] in keys
            }
        changes[profile] = {
            keys[row["metric"]]: paired_percent([case["base"] for case in row["pairs"]],
                                               [case["head"] for case in row["pairs"]])
            for row in summary["paired"] if row["profile"] == profile and row["metric"] in keys
        }
    return profiles, changes, summary["attempts"]


def strict_results(report):
    root = report / "setup" / "strict"
    cases = ElementTree.parse(root / "ctest.xml").findall(".//testcase")
    require(cases and not any(case.find("failure") is not None or case.find("error") is not None
                              for case in cases), f"{report}: strict test failure")
    skipped = [case.get("name") for case in cases if case.find("skipped") is not None]
    enabled = [case.get("name") for case in cases if case.find("skipped") is None]
    isolated = "DiskLimitedProducerLog.CapacityLimitedVolumePreservesPublicReceiveReplayAndRetry"
    require(not skipped or skipped == [isolated], f"{report}: unexpected strict skips {skipped}")
    require("primer_examples" in enabled and
            {"RecordedRetention", "PublicEphemeralQueue", "DiskLimitedProducerLog"}
            <= {name.split(".")[0] for name in enabled}, f"{report}: missing native qualification gates")
    log = (root / "disk-full.log").read_text()
    require("[  PASSED  ] 1 test." in log and "[  SKIPPED ]" not in log and
            f"[       OK ] {isolated}" in log,
            f"{report}: isolated volume exhaustion check did not run and pass")
    return {"ordinary_passed": len(enabled), "ordinary_skipped": skipped, "isolated_disk_full": "passed"}


def samples(path, fields):
    with path.open(newline="") as stream:
        rows = csv.DictReader(stream)
        require(rows.fieldnames == fields, f"{path}: sample fields changed")
        return [{key: int(value) for key, value in row.items()} for row in rows]


def payload_checksum(sequence, scheduled, offered):
    payload = struct.pack("<HHIQQQ", 1, 1, 0, sequence, scheduled, offered)
    payload += bytes((sequence + index) & 255 for index in range(32, 64))
    checksum = 14695981039346656037
    for byte in payload:
        checksum = ((checksum ^ byte) * 1099511628211) & ((1 << 64) - 1)
    return checksum


def p99(values):
    return sorted(values)[ceil(0.99 * len(values)) - 1]


def composed_attempt(attempt, lane):
    events = [json.loads(line) for line in (attempt / "events.jsonl").read_text().splitlines()]
    cycle_events = ["cycle"] * 4
    if lane == "pressure":
        cycle_events[1:1] = ["telemetry_flood", "telemetry_replacement"]
        cycle_events.append("telemetry_flood")
    require([event["event"] for event in events] == ["plan", "order_peers", *cycle_events, "complete"],
            f"{attempt}: incomplete or reordered event log")
    plan, peers, complete = events[0], events[1], events[-1]
    cycles = [event for event in events if event["event"] == "cycle"]
    expected = {"mode": lane, "cycles": 4, "orders_per_cycle": 4096, "offer_interval_ns": 40000,
                "order_payload_bytes": 64, "order_credit": 64, "order_extent_bytes": 32768,
                "ephemeral_payload_bytes": 1024, "ephemeral_slots": 64}
    require(all(plan[key] == value for key, value in expected.items()) and
            plan["page_bytes"] > 0 and plan["clock_resolution_ns"] > 0,
            f"{attempt}: workload geometry changed")
    page = plan["page_bytes"]
    mapped = (256 + 64 * (64 + 1024) + page - 1) // page * page
    require(plan["ephemeral_memory_bytes_per_generation"] == mapped,
            f"{attempt}: incorrect ephemeral Queue memory bound")
    require(peers["producer_pid"] != peers["consumer_pid"] and
            min(peers["producer_pid"], peers["consumer_pid"], peers["producer_incarnation"],
                peers["consumer_incarnation"]) > 0, f"{attempt}: worker identities are invalid")
    fields = ["cycle", "sequence", "scheduled_ns", "offered_ns"]
    identity = ["producer_incarnation", "payload_hash"]
    offers = samples(attempt / "offers.csv", [*fields, "accepted_ns", *identity, "queue_full"])
    deliveries = samples(attempt / "orders.csv", [*fields, "delivered_ns", *identity])
    require(len(offers) == len(deliveries) == complete["verified_orders"] == 16384 and
            complete["ephemeral_backing_files"] == complete["ephemeral_archive_records"] == 0,
            f"{attempt}: missing live completions or unexpected ephemeral files or archive")
    active_ns = 0
    for i, cycle in enumerate(cycles, 1):
        first = (i - 1) * 4096
        initial_schedule = offers[first]["scheduled_ns"]
        last_delivery = deliveries[first + 4095]["delivered_ns"]
        active_ns += last_delivery - initial_schedule
        require(cycle["cycle"] == i and
                cycle["retained_last"] == first + 4096 and
                first + 1 < cycle["retained_first"] <= cycle["retained_last"] and
                cycle["catchup_records"] == cycle["retained_last"] - cycle["retained_first"] + 1 and
                0 < cycle["removed_bytes"] == cycle["allocated_before_bytes"] - cycle["allocated_after_bytes"] and
                last_delivery <= cycle["source_close_started_ns"] <= cycle["reclaim_started_ns"] <=
                cycle["reclaim_finished_ns"] <= cycle["source_open_started_ns"] <=
                cycle["source_open_finished_ns"] <= cycle["catchup_finished_ns"],
                f"{attempt}: inconsistent retained range, timing or allocation in cycle {i}")
        if i > 1:
            require(cycles[i - 2]["catchup_finished_ns"] <= initial_schedule,
                    f"{attempt}: next live cycle overlapped maintenance")
        for offset, (offer, delivery) in enumerate(zip(offers[first:first + 4096],
                                                        deliveries[first:first + 4096], strict=True)):
            sequence = first + offset + 1
            scheduled, offered = offer["scheduled_ns"], offer["offered_ns"]
            require(offer["sequence"] == sequence and offer["cycle"] == i and
                    offer["producer_incarnation"] == peers["producer_incarnation"] and
                    scheduled == initial_schedule + offset * 40000 <= offered <= offer["accepted_ns"] and
                    offered <= delivery["delivered_ns"] and offer["queue_full"] >= 0 and
                    all(offer[key] == delivery[key] for key in fields + identity) and
                    offer["payload_hash"] == payload_checksum(sequence, scheduled, offered),
                    f"{attempt}: order identity, schedule or payload mismatch at sequence {sequence}")
    require(complete["archive_records"] == cycles[-1]["catchup_records"],
            f"{attempt}: archive does not match the final retained suffix")

    rejections = outage_deliveries = reset_ns = overlap = 0
    publish_rss = 0
    if lane == "pressure":
        floods = [event for event in events if event["event"] == "telemetry_flood"]
        reset = next(event for event in events if event["event"] == "telemetry_replacement")
        reset_ns = reset["resumed_ns"] - reset["kill_started_ns"]
        require(reset["cycle"] == 2 and reset["queue_resets"] == 1 and reset["fresh_sequence"] == 1 and
                reset["unread_retired_frames"] == 63 and reset["new_incarnation"] > reset["old_incarnation"] and
                reset["old_pid"] != reset["new_pid"] and
                floods[0]["sampled_ns"] <= reset["kill_started_ns"] <= reset["killed_ns"] and
                reset["killed_ns"] + 10_000_000 <= reset["replacement_started_ns"] <=
                floods[1]["started_ns"] <= reset["resumed_ns"] <= floods[1]["sampled_ns"],
                f"{attempt}: replacement did not reset and start a new telemetry generation")
        for flood, generation in zip(floods, ("old", "new"), strict=True):
            require(flood["pid"] == reset[f"{generation}_pid"] and
                    flood["pid"] not in (peers["producer_pid"], peers["consumer_pid"]) and
                    flood["incarnation"] == reset[f"{generation}_incarnation"] and flood["queue_full"] > 0 and
                    flood["started_ns"] < flood["sampled_ns"], f"{attempt}: missing pressure proof in {generation} generation")
        overlap = sum(any(flood["started_ns"] <= sample["delivered_ns"] <= flood["sampled_ns"]
                          for flood in floods) for sample in deliveries)
        outage_deliveries = sum(reset["killed_ns"] <= sample["delivered_ns"] < reset["replacement_started_ns"]
                                for sample in deliveries)
        require(overlap > 0 and outage_deliveries > 0, f"{attempt}: no live deliveries during pressure or peer outage")
        rejections = sum(flood["queue_full"] for flood in floods)
        publish_rss = max(flood["rss_peak_bytes"] for flood in floods)

    return {
        "completed_messages": len(deliveries),
        "completed_per_second": len(deliveries) * 1e9 / (cycles[-1]["catchup_finished_ns"] - offers[0]["scheduled_ns"]),
        "active_completed_per_second": len(deliveries) * 1e9 / active_ns,
        "delivery_p99_ns": p99([row["delivered_ns"] - row["offered_ns"] for row in deliveries]),
        "scheduled_delivery_p99_ns": p99([row["delivered_ns"] - row["scheduled_ns"] for row in deliveries]),
        "max_reclaim_ns": max(row["reclaim_finished_ns"] - row["reclaim_started_ns"] for row in cycles),
        "max_reopen_ns": max(row["source_open_finished_ns"] - row["source_open_started_ns"] for row in cycles),
        "max_catchup_ns": max(row["catchup_finished_ns"] - row["source_open_finished_ns"] for row in cycles),
        "max_maintenance_ns": max(row["catchup_finished_ns"] - row["source_close_started_ns"] for row in cycles),
        "peak_allocated_order_bytes": max(row["allocated_before_bytes"] for row in cycles),
        "remaining_allocated_order_bytes": cycles[-1]["allocated_after_bytes"],
        "remaining_filesystem_allocated_order_bytes": cycles[-1]["filesystem_allocated_after_bytes"],
        "retained_archive_records": complete["archive_records"],
        "order_queue_full_retries": sum(row["queue_full"] for row in offers),
        "telemetry_queue_full_rejections": rejections,
        "telemetry_replacement_ns": reset_ns,
        "telemetry_queue_resets": int(reset_ns > 0),
        "order_deliveries_during_telemetry_flood": overlap,
        "order_deliveries_while_telemetry_absent": outage_deliveries,
        "telemetry_mapping_bytes_per_generation": mapped,
        "order_producer_peak_rss_bytes": max(row["order_producer_rss_peak_bytes"] for row in cycles),
        "order_consumer_peak_rss_bytes": max(row["order_consumer_rss_peak_bytes"] for row in cycles),
        "telemetry_producer_peak_rss_bytes": publish_rss,
        "coordinator_peak_rss_bytes": complete["coordinator_rss_peak_bytes"],
    }


def composed_results(composed):
    require(tuple((composed / "plan.txt").read_text().splitlines()) == PLAN,
            f"{composed}: lane sequence changed")
    expected = [(f"{i:02d}-{lane}", lane) for i, lane in enumerate(PLAN, 1)]
    require({p.name for p in composed.iterdir() if p.is_dir()} == {tag for tag, _ in expected},
            f"{composed}: attempt directory roster changed")
    runs = {"control": [], "pressure": []}
    for tag, lane in expected:
        require((composed / (tag + ".log")).is_file(), f"{composed}: missing log for {tag}")
        runs[lane].append(composed_attempt(composed / tag, lane))
    summary = {lane: {key: distribution([attempt[key] for attempt in attempts]) for key in attempts[0]}
               for lane, attempts in runs.items()}
    effects = {metric: paired_percent(summary["control"][metric]["attempt_values"],
                                     summary["pressure"][metric]["attempt_values"])
               for metric in ("completed_per_second", "delivery_p99_ns", "scheduled_delivery_p99_ns")}
    return {"composed": summary, "composed_paired_change_percent": effects}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("evidence", type=Path)
    parser.add_argument("--head-root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    paired = ordinary.setup(options.head_root.resolve(strict=True))
    result = {"hosts": {}}
    pin = (options.evidence / "reproduction" / "candidate.commit").read_text().strip()
    require(len(pin) == 40 and all(digit in "0123456789abcdef" for digit in pin),
            "Invalid candidate commit")
    result.update(milestone_6_commit=BASE, milestone_8_commit=pin)
    for host in ("mac", "neo"):
        evidence = options.evidence / host
        require((evidence / "setup" / "m8.commit").read_text().strip() == pin,
                f"{host}: benchmark source pin differs")
        comparisons, changes, count = ordinary_results(paired, evidence / "ordinary", pin)
        composed = composed_results(evidence / "composed")
        result["hosts"][host] = {"ordinary": comparisons, "ordinary_paired_change_percent": changes,
                                 "ordinary_attempts": count, **composed, "strict": strict_results(evidence)}
        print(f"{host}: verified {count} ordinary and {len(PLAN)} composed attempts")
    with options.output.open("x") as stream:
        json.dump(result, stream, sort_keys=True, indent=2, allow_nan=False)
        stream.write("\n")


if __name__ == "__main__":
    main()
