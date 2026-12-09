#!/usr/bin/env python3
"""Render the matched transport comparison after replaying each host's data."""

import argparse
from pathlib import Path

import ephemeral_queue_study as study

CASES = (
    ("64B-unpaced", "64 B · unpaced"),
    ("1024B-unpaced", "1,024 B · unpaced"),
    ("64B-100000", "64 B · 100k offers/s"),
)
SERIES = (
    ("ephemeral-none", "Angaria Ephemeral None", "#15735E", "D", "white"),
    ("strict-none", "Angaria Recorded None", "#15735E", "o", "#15735E"),
    ("nanomsg", "nanomsg", "#B3550A", "o", "#B3550A"),
)
METRICS = (
    ("completed_messages_per_second", "Completed throughput (k messages/s)"),
    ("delivery_p99_ns", "Offer-to-delivery p99 (µs)"),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohorts", nargs=2, type=Path, help="restored macOS ARM64 and Linux ARM64 comparisons")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    cohorts = [study.verify(cohort) for cohort in args.cohorts]
    labels = [manifest["host"]["label"] for manifest, _ in cohorts]
    commits = {manifest["build"]["commit"] for manifest, _ in cohorts}
    if len(set(labels)) != 2 or len(commits) != 1:
        parser.error("Use distinct hosts on the same source revision")

    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.ticker import FuncFormatter, LogLocator, NullFormatter

    fig, axes = plt.subplots(2, 2, figsize=(11.5, 6.9), sharex="col", sharey=True)
    fig.subplots_adjust(left=0.23, bottom=0.15, right=0.96, top=0.82, wspace=0.23, hspace=0.5)
    fig.text(0.045, 0.94, "Ephemeral Queue transport", color="#183149", fontsize=20, fontweight="bold")
    fig.text(0.045, 0.884, "Step 8.2 · one producer, one consumer · four matched rounds",
             color="#405366", fontsize=10)
    for row, (host, (_, summary)) in enumerate(zip(labels, cohorts)):
        for col, (metric, axis_label) in enumerate(METRICS):
            axis = axes[row, col]
            if col == 0:
                axis.set_title(host, loc="left", fontsize=12, fontweight="bold", color="#183149")
            if col == 1:
                axis.set_xscale("log")
                axis.xaxis.set_major_locator(LogLocator(base=10, numticks=5))
                axis.xaxis.set_major_formatter(FuncFormatter(lambda value, _: f"{value:g}"))
                axis.xaxis.set_minor_formatter(NullFormatter())
            for index, (key, _) in enumerate(CASES):
                if index % 2 == 0:
                    axis.axhspan(index - 0.48, index + 0.48, color="#edf1f5", linewidth=0, zorder=0)
                for series_index, (profile, _, color, marker, fill) in enumerate(SERIES):
                    spread = summary[key][profile][metric]
                    low, point, high = (spread[field] / 1000 for field in ("minimum", "median", "maximum"))
                    axis.errorbar(point, index + (series_index - 1) * 0.24,
                                  xerr=[[point - low], [high - point]], color=color, fmt=marker,
                                  markerfacecolor=fill, markersize=6, linewidth=1.2, capsize=2, zorder=3)
            axis.set_ylim(len(CASES) - 0.5, -0.5)
            axis.set_yticks(range(len(CASES)), [label for _, label in CASES])
            axis.tick_params(length=0, labelsize=9)
            axis.spines[["top", "right", "left"]].set_visible(False)
            axis.spines["bottom"].set_color("#b3c2cf")
            axis.grid(axis="x", color="#dbe3e9", linewidth=0.7)
            if row == 1:
                axis.set_xlabel(axis_label + (" · log scale" if col else ""), fontsize=10)
    handles = [Line2D([], [], label=label, marker=marker, markerfacecolor=fill, color=color,
                      linestyle="None", markersize=6) for _, label, color, marker, fill in SERIES]
    fig.legend(handles=handles, loc="upper right", bbox_to_anchor=(0.97, 0.96), frameon=False, fontsize=9)
    fig.text(0.045, 0.035, "Points show the median of four attempts. Whiskers show the full range.",
             fontsize=9, color="#405366")
    fig.savefig(args.output, dpi=170)
    plt.close(fig)


if __name__ == "__main__":
    main()
