#!/usr/bin/env python3
"""Recompute matched reclamation results from the original per-delivery logs."""

import argparse
import hashlib
import json
import math
from pathlib import Path
import statistics


BATCHES = 12
MESSAGES_PER_BATCH = 512
MESSAGES = BATCHES * MESSAGES_PER_BATCH
REPETITIONS = 3
EXTENT_BYTES = 32 * 1024
HEADER_BYTES = 4096
PAYLOAD_RECORD_BYTES = (160 + 1024 + 63) // 64 * 64
DATA_ROWS = (EXTENT_BYTES - HEADER_BYTES) // PAYLOAD_RECORD_BYTES
INDEX_ROWS = (EXTENT_BYTES - HEADER_BYTES) // 40
LANES = ("baseline", "reclaim")
ATTEMPT_FIELDS = {"lane", "rep", "completed_messages", "elapsed_ns", "transport_ns",
                  "filesystem_allocated_bytes", "delivery_ns", "cycles"}
CYCLE_FIELDS = {"transport_ns", "reclaim_ns", "reopen_ns", "catchup_ns", "catchup_records",
                "retained_first", "allocated_before_bytes", "allocated_after_bytes", "removed_bytes"}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def integer(value, minimum=0):
    return type(value) is int and value >= minimum


def matching_json(lines, marker):
    # Direct test invocation emits bare records. Verbose CTest prefixes each
    # test-output line with the test number and a colon.
    for line in lines:
        prefix, found, raw = line.partition(marker + " ")
        if found and (not prefix or prefix.endswith(": ") and prefix[:-2].isdigit()):
            yield json.loads(raw)


def extent_counts(end):
    return ((end - 1) // DATA_ROWS + 1, (end - 1) // INDEX_ROWS + 1)


def removed_extents(first):
    return (first - 1) // DATA_ROWS + (first - 1) // INDEX_ROWS


def verify_attempt(attempt):
    require(set(attempt) == ATTEMPT_FIELDS, "Wrong attempt fields")
    lane = attempt["lane"]
    require(lane in LANES and integer(attempt["rep"], 1) and attempt["rep"] <= REPETITIONS,
            "Unexpected lane or repetition")
    require(attempt["completed_messages"] == MESSAGES and integer(attempt["elapsed_ns"], 1) and
            integer(attempt["transport_ns"], 1) and integer(attempt["filesystem_allocated_bytes"], 512) and
            attempt["filesystem_allocated_bytes"] % 512 == 0, "Invalid completion, time or allocation")
    delivery = attempt["delivery_ns"]
    cycles = attempt["cycles"]
    require(len(delivery) == MESSAGES and all(integer(sample, 1) for sample in delivery),
            "Wrong delivery timing population")
    require(len(cycles) == BATCHES, "Wrong maintenance timing population")
    first = 1
    for index, cycle in enumerate(cycles):
        require(set(cycle) == CYCLE_FIELDS and all(integer(value) for value in cycle.values()),
                "Wrong cycle fields or values")
        end = (index + 1) * MESSAGES_PER_BATCH
        total_extent_count = sum(extent_counts(end))
        before = HEADER_BYTES + (total_extent_count - removed_extents(first)) * EXTENT_BYTES
        if lane == "reclaim":
            first = (end - 1) // DATA_ROWS * DATA_ROWS + 1
        after = HEADER_BYTES + (total_extent_count - removed_extents(first)) * EXTENT_BYTES
        require(cycle["retained_first"] == first and cycle["catchup_records"] == end - first + 1,
                "Retained floor or Source catch-up differs from complete payload extent boundaries")
        require(cycle["allocated_before_bytes"] == before and cycle["allocated_after_bytes"] == after and
                cycle["removed_bytes"] == before - after, "Allocation counts disagree with retired file extents")
        require((cycle["reclaim_ns"] > 0) == (lane == "reclaim") and cycle["reopen_ns"] > 0 and
                cycle["catchup_ns"] > 0 and sum(delivery[end - MESSAGES_PER_BATCH:end]) <= cycle["transport_ns"],
                "Timing rows disagree with the cycle schedule")
    require(attempt["transport_ns"] == sum(cycle["transport_ns"] for cycle in cycles),
            "Transport time differs from the sum over measured cycles")
    require(attempt["elapsed_ns"] >= sum(cycle[key] for cycle in cycles for key in
                                        ("transport_ns", "reclaim_ns", "reopen_ns", "catchup_ns")),
            "Measured intervals exceed the complete elapsed time")


def per_attempt(attempt):
    cycles = attempt["cycles"]
    return {
        "completed_messages_per_second": MESSAGES * 1e9 / attempt["elapsed_ns"],
        "transport_messages_per_second": MESSAGES * 1e9 / attempt["transport_ns"],
        "delivery_p99_us": sorted(attempt["delivery_ns"])[(MESSAGES * 99 + 99) // 100 - 1] / 1000,
        "reclaim_max_us": max(cycle["reclaim_ns"] for cycle in cycles) / 1000,
        "source_open_max_us": max(cycle["reopen_ns"] for cycle in cycles) / 1000,
        "source_catchup_max_us": max(cycle["catchup_ns"] for cycle in cycles) / 1000,
        "producer_high_water_bytes": max(cycle["allocated_before_bytes"] for cycle in cycles),
        "producer_final_bytes": cycles[-1]["allocated_after_bytes"],
        "filesystem_allocated_bytes": attempt["filesystem_allocated_bytes"],
    }


def summarize(attempts):
    readings = [per_attempt(attempt) for attempt in attempts]
    return {metric: statistics.median(point[metric] for point in readings) for metric in readings[0]}


def read_host(path):
    data = path.read_bytes()
    lines = data.decode("utf-8").splitlines()
    require(any("[  PASSED  ] 1 test." in line for line in lines), f"Missing successful native test in {path}")
    original = list(matching_json(lines, "RETENTION_ATTEMPT"))
    reports = list(matching_json(lines, "RETENTION_SUMMARY"))
    expected_order = [(lane, repetition) for repetition in range(1, REPETITIONS + 1)
                      for lane in (LANES if repetition % 2 else reversed(LANES))]
    require([(attempt["lane"], attempt["rep"]) for attempt in original] == expected_order,
            f"Unexpected or incomplete attempt roster in {path}")
    require([report["lane"] for report in reports] == list(LANES), f"Wrong summary roster in {path}")
    for attempt in original:
        verify_attempt(attempt)
    lanes = {lane: [attempt for attempt in original if attempt["lane"] == lane] for lane in LANES}
    summary = {lane: summarize(attempts) for lane, attempts in lanes.items()}
    for report in reports:
        reconstructed = summary[report["lane"]]
        reported_fields = set(reconstructed) - {"source_catchup_max_us"}
        require(set(report) == {"lane", *reported_fields}, "Unexpected native summary fields")
        for key in reported_fields:
            require(math.isclose(report[key], reconstructed[key], rel_tol=0, abs_tol=0.00051),
                    f"Summary metric {key} differs from original samples in {path}")
    return {
        "raw_sha256": hashlib.sha256(data).hexdigest(),
        "attempts_per_lane": REPETITIONS,
        "messages_per_attempt": MESSAGES,
        "batch_messages": MESSAGES_PER_BATCH,
        "extent_bytes": EXTENT_BYTES,
        "summary": summary,
        "attempt_metrics": {lane: [per_attempt(attempt) for attempt in attempts] for lane, attempts in lanes.items()},
        "cycle_allocated_bytes": {lane: [statistics.median(attempt["cycles"][index]["allocated_after_bytes"]
                                                          for attempt in attempts)
                                         for index in range(BATCHES)] for lane, attempts in lanes.items()},
    }


def render(hosts, output):
    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.ticker import FuncFormatter, LogLocator

    green, navy, muted = "#15735E", "#183149", "#405366"
    modes = (("baseline", "Keep all history", "o", "-"), ("reclaim", "Reclaim consumed history", "D", "--"))
    figure, axes = plt.subplots(2, 2, figsize=(12.5, 7.5), layout="constrained", sharey="col")
    figure.get_layout_engine().set(rect=(0.01, 0.01, 0.98, 0.85))
    figure.text(0.5, 0.973, "Recorded history under periodic reclamation", color=navy,
                ha="center", va="top", fontweight="bold", fontsize=19)
    positions = list(range(1, BATCHES + 1))
    phases = ("reclaim_max_us", "source_open_max_us", "source_catchup_max_us")
    pauses = [result["summary"][lane][phase] / 1000 for result in hosts.values() for lane, *_ in modes
              for phase in phases if result["summary"][lane][phase] > 0]
    for row, (host, result) in enumerate(hosts.items()):
        storage, pause = axes[row]
        storage.set_title(f"{host} · Producer reservation after each batch", loc="left", color=navy,
                          fontweight="bold", fontsize=11)
        pause.set_title(f"{host} · Maintenance pauses", loc="left", color=navy,
                        fontweight="bold", fontsize=11)
        for lane, label, marker, line in modes:
            fill = green if lane == "baseline" else "white"
            storage.plot(positions, [item / 2**20 for item in result["cycle_allocated_bytes"][lane]],
                         color=green, marker=marker, markerfacecolor=fill, linestyle=line, label=label, markersize=5)
            values = result["summary"][lane]
            shift = -0.10 if lane == "baseline" else 0.10
            for position, phase in enumerate(phases):
                value = values[phase] / 1000
                if value > 0:
                    point = (position + shift, value)
                    pause.plot(*point, color=green, marker=marker, markerfacecolor=fill, markersize=7)
                    pause.annotate(f"{value:.3g}", point, xytext=(0, 7), textcoords="offset points",
                                   ha="center", va="bottom", color=muted, fontsize=8)
        storage.set_ylabel("Reserved files (MiB)", color=muted)
        storage.set_xlabel("Completed batch (512 messages each)", color=muted)
        storage.set_xticks(positions)
        storage.set_ylim(bottom=-0.2)
        pause.set_ylabel("Median of per-attempt maxima (ms)", color=muted)
        pause.set_xticks([0, 1, 2], ["Reclaim", "Reopen Source", "Replay retained frames"])
        pause.set_xlim(-0.29, 2.29)
        pause.set_yscale("log")
        pause.set_ylim(min(pauses) / 1.8, max(pauses) * 2.2)
        pause.yaxis.set_major_locator(LogLocator(base=10))
        pause.yaxis.set_major_formatter(FuncFormatter(lambda value, _: f"{value:g}"))
        for axis in (storage, pause):
            axis.spines[["right", "top"]].set_visible(False)
            axis.grid(axis="y", color="#dbe3e9", linewidth=0.8)
            axis.set_axisbelow(True)
    handles = [Line2D([], [], color=green, marker=marker, markerfacecolor=green if lane == "baseline" else "white",
                      linestyle=line, label=label) for lane, label, marker, line in modes]
    figure.legend(handles=handles, loc="upper center", bbox_to_anchor=(0.5, 0.925), ncol=2, frameon=False)
    figure.savefig(output, dpi=165)
    plt.close(figure)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mac", type=Path, help="Mac Studio raw timed.log")
    parser.add_argument("neo", type=Path, help="Neo raw timed.log")
    parser.add_argument("--output", type=Path, required=True, help="directory for verified summaries and figure")
    arguments = parser.parse_args()
    hosts = {"Mac Studio": read_host(arguments.mac), "Neo": read_host(arguments.neo)}
    require(hosts["Mac Studio"]["raw_sha256"] != hosts["Neo"]["raw_sha256"], "Two distinct raw host logs required")
    arguments.output.mkdir(parents=True, exist_ok=True)
    for key, result in zip(("mac", "neo"), hosts.values()):
        (arguments.output / f"{key}-summary.json").write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    render(hosts, arguments.output / "retention-comparison.png")
    print(f"Verified {2 * len(LANES) * REPETITIONS} matched attempts from the two original timed logs.")


if __name__ == "__main__":
    main()
