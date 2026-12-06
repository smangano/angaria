#!/usr/bin/env python3
"""Render qualification figures from the summary reconstructed from original samples."""

import argparse
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")

import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.ticker import MaxNLocator


HOSTS = (("mac", "Mac Studio"), ("neo", "Neo"))
NONE = "#15735E"
REQUIRED = "#176DB2"
NANOMSG = "#B3550A"
INK = "#183149"
MUTED = "#405366"
PROFILES = (
    ("public-send-recorded", "Angaria None", NONE),
    ("public-send-acknowledged", "Angaria Required", REQUIRED),
    ("nanomsg", "nanomsg", NANOMSG),
)
REVISIONS = (
    ("base", "Milestone 6 control", "o", False),
    ("head", "Milestone 8 candidate", "D", True),
)
CONDITIONS = (
    ("control", "Telemetry idle", "o", False),
    ("pressure", "Telemetry flood", "D", True),
)
METRICS = (
    ("completed_per_second", "Completed throughput (k messages/s)", 1_000),
    ("delivery_p99_ns", "Delivery p99 (µs)", 1_000),
)
MAINTENANCE = (("max_reclaim_ns", "Reclaim"), ("max_reopen_ns", "Source reopen"))


def draw_summary(axis, value, row, divisor, color, marker, filled):
    low, middle, high = (value[key] / divisor for key in ("min", "median", "max"))
    axis.errorbar(middle, row, xerr=[[middle - low], [high - middle]],
                  fmt=marker, color=color, markerfacecolor=color if filled else "white",
                  markersize=6, linewidth=1.4, capsize=2.8, zorder=3)


def style_axis(axis, labels, xlabel=None):
    for row in range(0, len(labels), 2):
        axis.axhspan(row - 0.47, row + 0.47, color="#EEF3F6", linewidth=0, zorder=0)
    axis.set_ylim(len(labels) - 0.5, -0.5)
    axis.set_yticks(range(len(labels)), labels)
    axis.tick_params(length=0, labelsize=10, colors=MUTED)
    axis.spines[["top", "right", "left"]].set_visible(False)
    axis.spines["bottom"].set_color("#B3C2CF")
    axis.grid(axis="x", color="#D8E1E8", linewidth=0.8)
    axis.xaxis.set_major_locator(MaxNLocator(nbins=5, min_n_ticks=3))
    if xlabel:
        axis.set_xlabel(xlabel, fontsize=10, color=INK)


def decorate(figure, title, detail, legend, color):
    figure.text(0.045, 0.94, title, fontsize=21, fontweight="bold", color=INK)
    figure.text(0.045, 0.885, detail, fontsize=10, color=MUTED)
    handles = [Line2D([], [], label=label, marker=marker, linestyle="None", markersize=6,
                      color=color, markerfacecolor=color if filled else "white")
               for _, label, marker, filled in legend]
    figure.legend(handles=handles, loc="upper right", bbox_to_anchor=(0.975, 0.985),
                  frameon=False, fontsize=9, labelcolor=INK)
    figure.text(0.045, 0.04, "Points show the median across attempts. Whiskers show the full attempt range.",
                fontsize=9, color=MUTED)


def plot_ordinary(hosts, output):
    figure, axes = plt.subplots(2, 2, figsize=(11.5, 7.1), sharex="col")
    figure.subplots_adjust(left=0.17, right=0.955, bottom=0.16, top=0.81, wspace=0.20, hspace=0.37)
    labels = [label for _, label, _ in PROFILES]
    for row, (host, name) in enumerate(HOSTS):
        ordinary = hosts[host]["ordinary"]
        axes[row, 0].set_title(name, loc="left", fontweight="bold", color=INK)
        for column, (metric, xlabel, divisor) in enumerate(METRICS):
            axis = axes[row, column]
            style_axis(axis, labels if column == 0 else [""] * len(labels), xlabel if row == 1 else None)
            for position, (profile, _, color) in enumerate(PROFILES):
                for revision_index, (revision, _, marker, filled) in enumerate(REVISIONS):
                    draw_summary(axis, ordinary[profile][revision][metric],
                                 position + (revision_index - 0.5) * 0.35, divisor, color, marker, filled)
    decorate(figure, "Direct IPC across Milestones 6 and 8",
             "64-byte messages · same-host matches · 64 Queue credits for Angaria", REVISIONS, INK)
    figure.savefig(output, dpi=170)
    plt.close(figure)


def plot_composed(hosts, output):
    figure, axes = plt.subplots(2, 3, figsize=(13.1, 7.1), sharex="col")
    figure.subplots_adjust(left=0.13, right=0.96, bottom=0.16, top=0.80, wspace=0.53, hspace=0.37)
    labels = [label for _, label, _, _ in CONDITIONS]
    for row, (host, name) in enumerate(HOSTS):
        composed = hosts[host]["composed"]
        axes[row, 0].set_title(name, loc="left", fontweight="bold", color=INK)
        for column, (metric, xlabel, divisor) in enumerate(METRICS):
            axis = axes[row, column]
            style_axis(axis, labels if column == 0 else [""] * len(labels), xlabel if row == 1 else None)
            for position, (condition, _, marker, filled) in enumerate(CONDITIONS):
                draw_summary(axis, composed[condition][metric], position, divisor, NONE, marker, filled)

        axis = axes[row, 2]
        style_axis(axis, [label for _, label in MAINTENANCE], "Largest pause per attempt (ms)" if row == 1 else None)
        for position, (metric, _) in enumerate(MAINTENANCE):
            for condition_index, (condition, _, marker, filled) in enumerate(CONDITIONS):
                draw_summary(axis, composed[condition][metric], position + (condition_index - 0.5) * 0.35,
                             1_000_000, NONE, marker, filled)
    decorate(figure, "Recorded orders under ephemeral telemetry load",
             "Angaria None orders · the same retention schedule in both conditions", CONDITIONS, NONE)
    figure.savefig(output, dpi=170)
    plt.close(figure)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path, help="qualification summary verified against original samples")
    parser.add_argument("--output-dir", required=True, type=Path)
    arguments = parser.parse_args()
    hosts = json.loads(arguments.summary.read_text(encoding="utf-8"))["hosts"]
    arguments.output_dir.mkdir(parents=True, exist_ok=True)
    plot_ordinary(hosts, arguments.output_dir / "ordinary-qualification.png")
    plot_composed(hosts, arguments.output_dir / "composed-qualification.png")


if __name__ == "__main__":
    main()
