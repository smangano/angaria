#!/usr/bin/env python3
"""Replay both hosts' original attempts before drawing Step 8.4 figures."""

import argparse
from pathlib import Path
import statistics

import producer_log_disk_limited_study as study


CASES = (("64B-unpaced", "64 B · unpaced"), ("1024B-unpaced", "1,024 B · unpaced"),
         ("1024B-100000", "1,024 B · 100k offers/s"))
STYLES = {
    "fixed": ("Angaria fixed · None", "#15735E", "o", "#15735E"),
    "segmented": ("Angaria segmented · None", "#15735E", "D", "white"),
    "disk-limited": ("Angaria disk-limited · None", "#15735E", "^", "white"),
    "nanomsg": ("nanomsg", "#B3550A", "o", "#B3550A"),
}
PALETTE = {"text": "#183149", "muted": "#405366", "grid": "#dbe3e9", "band": "#edf1f5"}


def read_hosts(cohort, directories):
    verified = [study.verify(path) for path in directories]
    reference = verified[0][0]
    builds = ("commit", "version", "source_sha256")
    study.require(len({manifest["host"]["label"] for manifest, _, _ in verified}) == 2,
                  "Use two distinct host collections")
    for manifest, _, _ in verified:
        study.require(manifest["options"]["cohort"] == cohort and
                      all(manifest["build"][key] == reference["build"][key] for key in builds) and
                      manifest["dependency"] == reference["dependency"],
                      "Use the same cohort, source revision and dependency pins on both hosts")
    return verified


def set_axis(axis, ylabel=None):
    axis.spines[["right", "top"]].set_visible(False)
    axis.grid(axis="x", color=PALETTE["grid"], linewidth=0.8)
    axis.tick_params(labelsize=9)
    if ylabel:
        axis.set_ylabel(ylabel)


def legend_handles(line_type, modes):
    return [line_type([], [], label=STYLES[mode][0], color=STYLES[mode][1], marker=STYLES[mode][2],
                      markerfacecolor=STYLES[mode][3], linestyle="None", markersize=7) for mode in modes]


def comparison(plt, line_type, data, output):
    metrics = (("completed_messages_per_second", "Completed throughput (k messages/s)"),
               ("delivery_p99_ns", "Actual offer to delivery p99 (µs)"),
               ("scheduled_delivery_p99_ns", "Scheduled offer to delivery p99 (µs)"))
    fig, axes = plt.subplots(2, 3, figsize=(15.8, 6.8), sharex="col")
    fig.subplots_adjust(left=0.177, bottom=0.16, right=0.97, top=0.78, wspace=0.34, hspace=0.47)
    fig.text(0.04, 0.94, "Disk-limited recorded producer logs", color=PALETTE["text"], fontsize=21, fontweight="bold")
    fig.text(0.04, 0.88, "One producer and one consumer · 64 Queue slots · four matched rounds · 256 KiB extents",
             color=PALETTE["muted"], fontsize=10)
    fig.legend(handles=legend_handles(line_type, STYLES), loc="upper right", bbox_to_anchor=(0.98, 0.96),
               ncol=2, frameon=False, fontsize=8)
    for col, (metric, label) in enumerate(metrics):
        for row, (manifest, summary, _) in enumerate(data):
            axis = axes[row, col]
            cases = CASES if col < 2 else CASES[-1:]
            if row == 0:
                title = label if col < 2 else label + "\n1,024 B at 100k offers/s"
                axis.set_title(title, loc="left", fontsize=10, fontweight="bold", color=PALETTE["text"])
            if col == 0:
                axis.set_ylabel(manifest["host"]["label"], rotation=0, ha="right", va="center", labelpad=13,
                                fontsize=10, fontweight="bold", color=PALETTE["text"])
            for index, (case, _) in enumerate(cases):
                if index % 2 == 0 and len(cases) > 1:
                    axis.axhspan(index - 0.48, index + 0.48, color=PALETTE["band"], linewidth=0, zorder=0)
                for mode_index, (mode, (_, color, marker, fill)) in enumerate(STYLES.items()):
                    values = summary[case][mode][metric]
                    low, point, high = (values[key] / 1000 for key in ("minimum", "median", "maximum"))
                    offset = (mode_index - 1.5) * 0.19
                    axis.errorbar(point, index + offset, xerr=[[point - low], [high - point]], color=color,
                                  fmt=marker, markerfacecolor=fill, markersize=6, linewidth=1.1, capsize=2, zorder=3)
            axis.set_yticks(range(len(cases)), [name for _, name in cases] if col == 0 else [])
            axis.set_ylim(len(cases) - 0.5, -0.5)
            axis.tick_params(axis="y", length=0)
            if col != 0:
                axis.set_xscale("log")
            set_axis(axis)
    fig.text(0.04, 0.06, "Points show the median of four attempts. Whiskers show the full range. Latency axes are logarithmic.",
             fontsize=9, color=PALETTE["muted"])
    fig.savefig(output, dpi=160)
    plt.close(fig)


def memory(plt, line_type, data, output):
    modes = ("segmented", "disk-limited")
    fig, axes = plt.subplots(2, 2, figsize=(12, 7), sharex=True)
    fig.subplots_adjust(left=0.10, bottom=0.15, right=0.97, top=0.78, wspace=0.26, hspace=0.45)
    fig.text(0.04, 0.94, "Resident memory as recorded history grows", color=PALETTE["text"], fontsize=21, fontweight="bold")
    fig.text(0.04, 0.88, "262,144 measured messages per attempt · 1,024 B payload · eight Queue slots · two matched rounds",
             color=PALETTE["muted"], fontsize=10)
    fig.legend(handles=legend_handles(line_type, modes), loc="upper right", bbox_to_anchor=(0.98, 0.95),
               frameon=False, fontsize=8)
    for row, (manifest, _, attempts) in enumerate(data):
        for col, (role, title) in enumerate((("producer-0", "Producer"), ("consumer", "Consumer"))):
            axis = axes[row, col]
            axis.set_title(f'{manifest["host"]["label"]} · {title}', loc="left", fontsize=11,
                           fontweight="bold", color=PALETTE["text"])
            for mode in modes:
                trials = [attempt["memory"][role] for attempt in attempts if attempt["request"]["mode"] == mode]
                points = [[sample["rss_bytes"] / (1 << 20) for sample in trial] for trial in trials]
                observations = list(zip(*points))
                x = [sample["completed"] / 1000 for sample in trials[0]]
                _, color, marker, fill = STYLES[mode]
                line = "-" if mode == "segmented" else "--"
                axis.plot(x, [statistics.median(group) for group in observations], color=color, linestyle=line,
                          marker=marker, markerfacecolor=fill, markersize=5)
                axis.fill_between(x, [min(group) for group in observations], [max(group) for group in observations],
                                  color=color, alpha=0.13)
            set_axis(axis, "Resident memory (MiB)" if col == 0 else None)
            axis.grid(axis="y", color=PALETTE["grid"], linewidth=0.8)
            if row == 1:
                axis.set_xlabel("Completed messages (thousands)")
    fig.text(0.04, 0.055, "Actor RSS includes resident file mappings. Kernel file-cache occupancy is outside these measurements.",
             fontsize=9, color=PALETTE["muted"])
    fig.savefig(output, dpi=160)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--comparison", type=Path, nargs=2, required=True, metavar=("MAC", "NEO"))
    parser.add_argument("--long", type=Path, nargs=2, required=True, metavar=("MAC", "NEO"))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    comparisons = read_hosts("comparison", args.comparison)
    long = read_hosts("long", args.long)
    for (comparison_manifest, _, _), (long_manifest, _, _) in zip(comparisons, long):
        study.require(comparison_manifest["build"] == long_manifest["build"] and
                      comparison_manifest["host"] == long_manifest["host"],
                      "Each host requires matched comparison and long-run builds")

    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D

    args.output.mkdir(parents=True, exist_ok=True)
    comparison(plt, Line2D, comparisons, args.output / "disk-limited-transport.png")
    memory(plt, Line2D, long, args.output / "disk-limited-memory.png")


if __name__ == "__main__":
    main()
