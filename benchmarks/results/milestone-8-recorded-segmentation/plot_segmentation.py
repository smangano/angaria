#!/usr/bin/env python3
"""Plot matched producer-log results after replaying both raw cohorts."""

import argparse
from pathlib import Path

import producer_log_segment_study as study

CASES = (
    ("64B-unpaced", "64 B · unpaced"),
    ("1024B-unpaced", "1,024 B · unpaced"),
    ("1024B-100000", "1,024 B · 100k offers/s"),
)
SERIES = (
    ("fixed", "Angaria Fixed None", "#15735E", "o", "#15735E"),
    ("segmented", "Angaria Segmented None", "#15735E", "D", "white"),
    ("nanomsg", "nanomsg", "#B3550A", "o", "#B3550A"),
)
METRICS = (
    ("completed_messages_per_second", "Completed throughput (k messages/s)", SERIES),
    ("delivery_p99_ns", "Offer-to-delivery p99 (µs)", SERIES),
    ("first_send_in_segment_p99_ns", "First send in new segment p99 (µs)", (SERIES[1],)),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohorts", nargs=2, type=Path, help="restored macOS ARM64 and Linux ARM64 comparisons")
    parser.add_argument("--output", required=True, type=Path)
    args = parser.parse_args()
    cohorts = [study.verify(cohort) for cohort in args.cohorts]
    first, second = (manifest for manifest, _ in cohorts)
    labels = [manifest["host"]["label"] for manifest, _ in cohorts]
    if (first["options"]["smoke"] or second["options"]["smoke"] or len(set(labels)) != 2 or
            first["build"]["commit"] != second["build"]["commit"] or
            first["build"]["source_sha256"] != second["build"]["source_sha256"] or
            first["dependency"] != second["dependency"]):
        parser.error("Use formal comparisons from distinct hosts with the same source revision and dependencies")

    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.ticker import FuncFormatter, LogLocator, NullFormatter

    fig, axes = plt.subplots(2, 3, figsize=(15.6, 6.8), sharex="col", sharey=True)
    fig.subplots_adjust(left=0.16, bottom=0.17, right=0.97, top=0.82, wspace=0.25, hspace=0.43)
    fig.text(0.04, 0.94, "Recorded producer log segmentation", color="#183149", fontsize=20, fontweight="bold")
    fig.text(0.04, 0.88, "Step 8.3 · one producer, one consumer · four matched rounds · 256 KiB extents",
             color="#405366", fontsize=10)

    for col, (metric, axis_label, series) in enumerate(METRICS):
        logarithmic = col != 0 and all(summary[key][mode][metric]["minimum"] > 0
                                        for _, summary in cohorts for key, _ in CASES for mode, *_ in series)
        for row, (host, (_, summary)) in enumerate(zip(labels, cohorts)):
            axis = axes[row, col]
            if col == 0:
                axis.set_title(host, loc="left", fontsize=12, fontweight="bold", color="#183149")
            if logarithmic:
                axis.set_xscale("log")
                axis.xaxis.set_major_locator(LogLocator(base=10, numticks=5))
                axis.xaxis.set_major_formatter(FuncFormatter(lambda value, _: f"{value:g}"))
                axis.xaxis.set_minor_formatter(NullFormatter())
            for index, (case, _) in enumerate(CASES):
                if index % 2 == 0:
                    axis.axhspan(index - 0.48, index + 0.48, color="#edf1f5", linewidth=0, zorder=0)
                for series_index, (mode, _, color, marker, fill) in enumerate(series):
                    spread = summary[case][mode][metric]
                    low, point, high = (spread[key] / 1000 for key in ("minimum", "median", "maximum"))
                    shift = (series_index - (len(series) - 1) / 2) * 0.24
                    axis.errorbar(point, index + shift, xerr=[[point - low], [high - point]],
                                  color=color, fmt=marker, markerfacecolor=fill, markersize=6,
                                  linewidth=1.2, capsize=2, zorder=3)
            axis.set_ylim(len(CASES) - 0.5, -0.5)
            axis.set_yticks(range(len(CASES)), [label for _, label in CASES])
            axis.tick_params(length=0, labelsize=9)
            axis.spines[["top", "right", "left"]].set_visible(False)
            axis.spines["bottom"].set_color("#b3c2cf")
            axis.grid(axis="x", color="#dbe3e9", linewidth=0.7)
            if row == 1:
                axis.set_xlabel(axis_label + (" · log scale" if logarithmic else ""), fontsize=10)

    handles = [Line2D([], [], label=label, marker=marker, markerfacecolor=fill, color=color,
                      linestyle="None", markersize=6) for _, label, color, marker, fill in SERIES]
    fig.legend(handles=handles, loc="upper right", bbox_to_anchor=(0.97, 0.96), frameon=False, fontsize=9)
    fig.text(0.04, 0.05, "Points show the median of four attempts. Whiskers show the full range. "
             "First-send timing includes producer backpressure.", fontsize=9, color="#405366")
    fig.savefig(args.output, dpi=170)
    plt.close(fig)


if __name__ == "__main__":
    main()
