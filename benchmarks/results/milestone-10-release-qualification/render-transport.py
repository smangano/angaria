#!/usr/bin/env python3
"""Plot reconstructed Step 10.5 transport summaries with Matplotlib."""

import argparse
import json
from math import isfinite
from pathlib import Path

import matplotlib
matplotlib.use("Agg")

from matplotlib import pyplot as plt
from matplotlib.patches import Patch
from matplotlib.ticker import MaxNLocator

# The raw summaries retain their original cohort identifiers.
ARCHIVED_HOSTS = ("Mac Studio", "Neo", "GitHub Linux x86-64")
HOSTS = ("macOS ARM64", "Linux ARM64", "Hosted Linux x86-64")
RELEASE_HOSTS = ("macOS ARM64 dedicated", "Linux ARM64", "GitHub Linux x86-64")
CASES = (("fixed-64", "Fixed 64-byte payloads"),
         ("mixed-64-to-1024", "Mixed payloads · 64, 129, 511 and 1,024 bytes"))
# Keep the established Milestone 8 and 9 profile palette.
LANES = (("candidate/recover-none", "Angaria None", "#15735E"),
         ("candidate/recover-required", "Angaria Required", "#176DB2"),
         ("candidate/nanomsg", "nanomsg", "#B3550A"))
METRICS = (("delivery_p99_ns", "Delivery p99 (µs)  ·  lower is better", 1_000, ".1f"),
           ("completed_messages_per_second", "Verified throughput (Mmsg/s)  ·  higher is better", 1_000_000, ".2f"))
INK, MUTED, GRID = "#192D39", "#506773", "#DBE5EA"


def read_summary(path):
    data = json.loads(path.read_text())
    if data.get("format") != "angaria-release-qualification-transport-v1":
        raise ValueError(f"{path} does not contain a Step 10.5 transport summary")
    for key, _ in CASES:
        workload = data["cases"][key]["workload"]
        if workload["ring_slots"] != 64 or workload["inputs"] != 1:
            raise ValueError(f"{path} has a different Queue credit or input configuration")
    return data


def render(inputs, output):
    summaries = [read_summary(path) for path in inputs]
    if tuple(item["host"] for item in summaries) not in (ARCHIVED_HOSTS, HOSTS, RELEASE_HOSTS):
        raise ValueError("Supply the macOS ARM64, Linux ARM64, and hosted Linux x86-64 summaries in that order")
    if len({item["sources"]["candidate"]["commit"] for item in summaries}) != 1:
        raise ValueError("Plot inputs must describe the same candidate commit")
    for key, _ in CASES:
        workload = summaries[0]["cases"][key]["workload"]
        if any(item["cases"][key]["workload"] != workload for item in summaries[1:]):
            raise ValueError(f"The three summaries use different workloads for {key}")
    matplotlib.rcParams.update({"font.family": "DejaVu Sans", "svg.fonttype": "none",
                                "svg.hashsalt": "angaria-m10-transport-v1", "text.color": INK})
    fig, axes = plt.subplots(2, 2, figsize=(13.2, 8.3))
    fig.subplots_adjust(left=0.19, right=0.965, bottom=0.115, top=0.80, wspace=0.15, hspace=0.55)
    fig.text(0.044, 0.95, "Angaria release transport qualification", size=22, weight="bold")
    fig.text(0.044, 0.91,
             "One producer and one consumer · 64 Angaria Queue credits · medians across attempts",
             size=11, color=MUTED)
    handles = [Patch(facecolor=color, label=label) for _, label, color in LANES]
    fig.legend(handles=handles, loc="upper left", bbox_to_anchor=(0.036, 0.886), ncols=3,
               frameon=False, fontsize=10, columnspacing=1.5)
    fig.text(0.044, 0.041,
             "Delivery p99 ends at receive. Throughput counts verified consumer completions. "
             "Angaria Required also completes processing acknowledgments.",
             size=9, color=MUTED)
    host_centers = [0, 1, 2]
    offsets = (-0.24, 0, 0.24)
    for column, (metric, xlabel, divisor, number_format) in enumerate(METRICS):
        all_values = [item["cases"][case]["medians"][lane][metric] / divisor
                      for item in summaries for case, _ in CASES for lane, _, _ in LANES]
        if not all(isfinite(value) and value > 0 for value in all_values):
            raise ValueError(f"Invalid {metric} values")
        xmax = max(all_values) * 1.21
        for row, (case, case_label) in enumerate(CASES):
            ax = axes[row, column]
            ax.set_xlim(0, xmax)
            ax.set_ylim(2.56, -0.56)
            ax.set_axisbelow(True)
            ax.xaxis.set_major_locator(MaxNLocator(nbins=5, min_n_ticks=4))
            ax.grid(axis="x", color=GRID, linewidth=0.8)
            ax.axhspan(0.5, 1.5, facecolor="#F3F6F8", zorder=0)
            ax.set_yticks(host_centers, HOSTS if column == 0 else [""] * len(HOSTS))
            ax.tick_params(axis="both", length=0, labelsize=10, colors=MUTED, pad=7)
            ax.spines[["left", "right", "top"]].set_visible(False)
            ax.spines["bottom"].set_color(GRID)
            ax.set_xlabel(xlabel, labelpad=8, color=INK, fontsize=10)
            if column == 0:
                ax.set_title(case_label, loc="left", pad=13, size=12, weight="bold")
            for offset, (lane, _, color) in zip(offsets, LANES):
                values = [item["cases"][case]["medians"][lane][metric] / divisor for item in summaries]
                locations = [center + offset for center in host_centers]
                ax.barh(locations, values, height=0.20, color=color)
                for y, value in zip(locations, values):
                    ax.text(value + xmax * 0.015, y, format(value, number_format),
                            ha="left", va="center", size=9, color=INK)
    kind = output.suffix.lower()
    if kind not in (".svg", ".png"):
        raise ValueError("Choose an SVG or PNG output file")
    metadata = {"Creator": "Angaria transport qualification", "Date": None} if kind == ".svg" else {
        "Software": "Angaria transport qualification"}
    fig.savefig(output, dpi=160, metadata=metadata, facecolor="white")
    plt.close(fig)
    if kind == ".svg":
        output.write_text("\n".join(line.rstrip() for line in output.read_text().splitlines()) + "\n")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mac", type=Path)
    parser.add_argument("neo", type=Path)
    parser.add_argument("linux_x86_64", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    render((args.mac, args.neo, args.linux_x86_64), args.output)


if __name__ == "__main__":
    main()
