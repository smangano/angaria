#!/usr/bin/env python3
"""Plot paired Neo Source-operation measurements from the verified summaries."""

import argparse
from dataclasses import dataclass
import json
from math import ceil, floor, isfinite
from pathlib import Path
from statistics import median
import sys

sys.dont_write_bytecode = True
from plot_history import GRID, INK, MUTED, NONE, REQUIRED, Plot


@dataclass(frozen=True)
class Change:
    minimum: float
    median: float
    maximum: float

    def __post_init__(self):
        values = (self.minimum, self.median, self.maximum)
        if not all(map(isfinite, values)) or values != tuple(sorted(values)):
            raise ValueError(f"Invalid range of paired changes: {values}")


@dataclass(frozen=True)
class Workload:
    label: str
    pairs: int
    changes: dict[tuple[str, str], Change]


PROFILES = (
    ("None", "public-send-recorded", "recover-none", NONE),
    ("Required", "public-send-acknowledged", "recover-required", REQUIRED),
)
METRICS = (
    ("completed_rate", "completed_messages_per_second"),
    ("delivery_p99", "delivery_latency.p99_ns"),
)


def fixed_workload(summary, label):
    case = "credit-64"
    paired = {(row["case"], row["profile"], row["metric"]): row for row in summary["paired"]}
    counts = set()
    changes = {}
    for name, profile, _, _ in PROFILES:
        for metric, _ in METRICS:
            pairs = paired[(case, profile, metric)]["pairs"]
            counts.add(len(pairs))
            percentages = [100 * (pair["head"] / pair["base"] - 1) for pair in pairs]
            changes[(name, metric)] = Change(min(percentages), median(percentages), max(percentages))
    count, = counts
    return Workload(label, count, changes)


def mixed_workload(summary):
    counts = set()
    changes = {}
    for name, _, profile, _ in PROFILES:
        measurements = summary["profiles"][profile]
        counts.add(len(measurements["measured_pairs"]))
        for metric, mixed_metric in METRICS:
            changes[(name, metric)] = Change(**measurements["paired_change_percent"][mixed_metric])
    count, = counts
    if count == 0:
        raise ValueError("Missing paired mixed-length measurements")
    return Workload("Mixed lengths", count, changes)


def axis_ticks(changes, normal_span, preferred_step):
    low = min(normal_span[0], *(change.minimum for change in changes))
    high = max(normal_span[1], *(change.maximum for change in changes))
    step = preferred_step
    while ceil(high / step) - floor(low / step) > 8:
        step *= 2
    return tuple(index * step for index in range(floor(low / step), ceil(high / step) + 1))


def plot_metric(plot, x, title, direction, metric, workloads, normal_span, preferred_step):
    y = 151
    plot.rect(x, y, 527, 357, "white", GRID, radius=12)
    plot.text(x + 20, y + 37, title, size=20, weight=700)
    plot.text(x + 505, y + 69, "Median change", size=13, color=MUTED, weight=650, anchor="end")
    changes = [workload.changes[(name, metric)] for workload in workloads for name, *_ in PROFILES]
    ticks = axis_ticks(changes, normal_span, preferred_step)
    inner_left = x + 119
    inner_width = 280

    def position(value):
        return inner_left + (value - ticks[0]) * inner_width / (ticks[-1] - ticks[0])

    for tick in ticks:
        px = position(tick)
        plot.line(px, y + 79, px, y + 292, GRID if tick else "#77909E", 1 if tick else 2)
        plot.text(px, y + 315, f"{tick:g}%", size=11, color=MUTED, anchor="middle")
    plot.text(x + 505, y + 338, direction, size=13, color=MUTED, weight=600, anchor="end")

    for index, workload in enumerate(workloads):
        group_y = y + 92 + 70 * index
        plot.text(x + 20, group_y, f"{workload.label} · {workload.pairs} pairs", size=13, color=MUTED, weight=650)
        for offset, (name, _, _, color) in enumerate(PROFILES):
            row_y = group_y + 19 + offset * 21
            value = workload.changes[(name, metric)]
            left, middle, right = map(position, (value.minimum, value.median, value.maximum))
            plot.text(x + 20, row_y + 4, name, size=13, color=color, weight=650)
            plot.line(left, row_y, right, row_y, color, 2, 0.55)
            plot.line(left, row_y - 4, left, row_y + 4, color, 1.3, 0.65)
            plot.line(right, row_y - 4, right, row_y + 4, color, 1.3, 0.65)
            plot.rect(middle - 4, row_y - 4, 8, 8, color, radius=1)
            plot.text(x + 505, row_y + 4, f"{value.median:+.1f}%", size=14, color=color, weight=700, anchor="end")


def render(first, repeat, mixed, output):
    workloads = (
        fixed_workload(first, "Fixed 64 B, first run"),
        fixed_workload(repeat, "Fixed 64 B, repeat"),
        mixed_workload(mixed),
    )
    lengths = ", ".join(map(str, mixed["lengths"]))
    plot = Plot(1120, 579, "Source operation optimization on Neo",
                "Paired completed throughput and delivery p99 changes across two fixed-length runs and a mixed-length run.")
    plot.rect(0, 0, 1120, 579, "#F4F7F9")
    plot.text(24, 49, "Source operation optimization on Neo", size=32, weight=750)
    plot.text(24, 80, "Each pair compares the candidate with the baseline from the same round.", size=16, color=MUTED)
    plot.rect(24, 110, 8, 8, NONE, radius=1)
    plot.text(42, 119, "Angaria None", size=14, color=NONE, weight=700)
    plot.rect(184, 110, 8, 8, REQUIRED, radius=1)
    plot.text(202, 119, "Angaria Required", size=14, color=REQUIRED, weight=700)
    plot.text(570, 119, "Markers are medians. Whiskers show the minimum and maximum paired changes.", color=MUTED)

    plot_metric(plot, 24, "Completed throughput change (%)", "Higher is better →", "completed_rate", workloads,
                (-5, 10), 2.5)
    plot_metric(plot, 569, "Delivery p99 change (%)", "← Lower is better", "delivery_p99", workloads, (-80, 20), 20)

    plot.text(24, 544, f"Mixed-length workload cycles through {lengths} byte payloads.", size=14, color=MUTED)
    plot.save(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("fixed_first", type=Path)
    parser.add_argument("fixed_repeat", type=Path)
    parser.add_argument("mixed", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    summaries = [json.loads(path.read_text(encoding="utf-8"))
                 for path in (args.fixed_first, args.fixed_repeat, args.mixed)]
    render(*summaries, args.output)


if __name__ == "__main__":
    main()
