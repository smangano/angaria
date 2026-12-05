#!/usr/bin/env python3
"""Replay both raw cohorts and render the Step 7.5 comparison."""

import argparse
from pathlib import Path

import credit_wait_study
import matplotlib
import matplotlib.pyplot as plt
from matplotlib.patches import Patch


FIELDS = (
    ("stalled-one-credit", "producer_cpu_pct", "Stalled producer CPU (%)", 1),
    ("stalled-one-credit", "credit_to_accept_upper_p99_ns", "Credit-to-accept p99 upper bound (µs)", 1000),
    ("sustained-64-credit", "completed_messages_per_second", "Sustained throughput (k messages/s)", 1000),
)
COLORS = {"rr-none": "#15735E", "rr-required": "#176DB2"}
MODES = (
    ("spin", "retry", "Spin retry", ""),
    ("spin", "native", "Spin wait", "///"),
    ("eventfd", "retry", "EventFd retry", "xx"),
    ("eventfd", "native", "EventFd wait", "."),
)
BAR_WIDTH = .36


def draw_panel(axis, summary, host, case, metric, label, divisor):
    lanes = summary[case]
    groups = []
    for backend, method, mode_label, hatch in MODES:
        matching = [(profile, lanes[f"candidate {backend} {method} {profile}"][metric])
                    for profile in COLORS
                    if metric in lanes.get(f"candidate {backend} {method} {profile}", {})]
        if not matching:
            continue
        position = len(groups)
        for index, (profile, value) in enumerate(matching):
            median = value["median"] / divisor
            extent = [[median - value["min"] / divisor], [value["max"] / divisor - median]]
            offset = (index - (len(matching) - 1) / 2) * BAR_WIDTH
            axis.bar(position + offset, median, width=BAR_WIDTH, yerr=extent, capsize=2,
                     color=COLORS[profile], edgecolor="#25343D", hatch=hatch)
        groups.append(mode_label)
    axis.set_xticks(range(len(groups)), groups)
    axis.set_title(f"{host} · {label}")
    axis.grid(axis="y", alpha=.25)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", type=Path, nargs=2)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    observations = [credit_wait_study.verify(directory) for directory in args.inputs]
    matplotlib.use("Agg")
    figure, axes = plt.subplots(len(observations), len(FIELDS), figsize=(15, 7.5), layout="constrained")
    for row, (host, summary) in enumerate(observations):
        for axis, field in zip(axes[row], FIELDS):
            draw_panel(axis, summary, host, *field)
    figure.legend([Patch(facecolor=color) for color in COLORS.values()], ["None", "Required"],
                  loc="outside lower center", ncols=2, frameon=False, title="Acknowledgment mode")
    figure.suptitle("Step 7.5 · 64-byte recorded Queue credit\nMedians and full run ranges")
    figure.savefig(args.output, dpi=150)
    plt.close(figure)


if __name__ == "__main__":
    main()
