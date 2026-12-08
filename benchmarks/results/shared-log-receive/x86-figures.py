"""Plot the two independent hosted x86-64 qualification jobs."""

import argparse
import json
from pathlib import Path
from statistics import median

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.ticker import FuncFormatter, LogLocator

from figures import MODES, paired, picked

CASES = {
    "distinct-1": "1 input · distinct",
    "distinct-2": "2 inputs · distinct",
    "shared-2": "2 inputs · shared",
    "shared-4": "4 inputs · shared",
    "shared-8": "8 inputs · shared",
    "shared-8-skewed": "8 inputs · shared, skewed",
}


def read(directory, vm, cohort):
    return json.loads((directory / f"x86-vm-{vm}-{cohort}.json").read_text())["rows"]


def scaling(directory, output):
    fig, axes = plt.subplots(2, 3, figsize=(12.8, 7.4))
    columns = (
        ("completed_per_second", "Completed throughput", "Throughput (kmsg/s)"),
        ("worst_delivery_p99_ns", "Worst-input delivery p99", "Latency (µs, log scale)"),
        ("consumer_cpu_ns_per_message", "Consumer CPU per completion", "CPU time (µs/message)"),
    )
    for vm in (1, 2):
        rows = read(directory, vm, "formal")
        for j, (key, title, unit) in enumerate(columns):
            ax = axes[vm - 1, j]
            for mode, (_, color) in MODES.items():
                sign = -1 if mode == "rr-none" else 1
                for arm, line in (("stock", "--"), ("candidate", "-")):
                    series = [list(picked(rows, key, f"shared-{n}", mode, arm).values()) for n in (2, 4, 8)]
                    x = [index + 0.035 * sign for index in range(3)]
                    ax.plot(
                        x,
                        [median(values) / 1000 for values in series],
                        line,
                        color=color,
                        lw=2.2,
                        marker="D",
                        markersize=6,
                        markeredgecolor="white",
                    )
                    ax.vlines(
                        x,
                        [min(values) / 1000 for values in series],
                        [max(values) / 1000 for values in series],
                        colors=color,
                        alpha=0.25,
                        lw=1.5,
                    )
            ax.set_xticks([0, 1, 2], ["2 inputs", "4 inputs", "8 inputs"])
            ax.set_title(f"Linux x86-64 · VM {vm}", loc="left", fontsize=11, weight="bold")
            ax.set_ylabel(unit)
            if j == 1:
                ax.set_yscale("log")
                ax.yaxis.set_major_locator(LogLocator(base=10, subs=(1, 2, 5)))
                ax.yaxis.set_major_formatter(FuncFormatter(lambda value, _: f"{value:g}"))
            else:
                ax.set_ylim(bottom=0)
            ax.grid(axis="y", alpha=0.2)
            if vm == 1:
                ax.text(0, 1.25, title, transform=ax.transAxes, fontsize=12, weight="bold")
    fig.suptitle(
        "Shared-log receive on hosted Linux x86-64", x=0.026, y=0.97, ha="left", fontsize=19, weight="bold"
    )
    fig.text(
        0.026, 0.904, "Balanced traffic · 64-byte messages · RoundRobin · six pairs on each VM", fontsize=11
    )
    handles = [Line2D([0], [0], color=c, marker="D", label=n, linewidth=2) for n, c in MODES.values()]
    handles += [
        Line2D([0], [0], color="#66737e", linestyle=line, label=name, linewidth=2)
        for line, name in (("--", "Stock"), ("-", "Cached route filter"))
    ]
    fig.legend(handles=handles, loc="lower left", bbox_to_anchor=(0.026, 0.056), ncol=4, frameon=False)
    fig.text(
        0.028,
        0.03,
        "Diamonds show trial medians. Vertical bars span the six trials. Latency starts at the actual offer.",
        fontsize=9.5,
    )
    fig.subplots_adjust(left=0.084, right=0.984, bottom=0.17, top=0.782, hspace=0.50, wspace=0.40)
    fig.savefig(output / "linux-x86-scaling.png", dpi=155)
    plt.close(fig)


def comparisons(directory, output):
    fig, axes = plt.subplots(2, 2, figsize=(12.65, 7.9), sharex="col")
    columns = (
        ("completed_per_second", "Completed throughput change (%) · higher is better"),
        ("worst_delivery_p99_ns", "Worst-input delivery p99 change (%) · lower is better"),
    )
    for vm in (1, 2):
        rows, control = [read(directory, vm, cohort) for cohort in ("formal", "control")]
        for j, (key, label) in enumerate(columns):
            ax = axes[vm - 1, j]
            ax.axvline(0, color="#7a838a", lw=0.9)
            for i, name in enumerate(CASES):
                for mode, (_, color) in MODES.items():
                    y = -i + (0.135 if mode == "rr-none" else -0.135)
                    sample = paired(rows, key, name, mode)
                    ax.plot([min(sample), max(sample)], [y, y], color=color, lw=1.4, alpha=0.38)
                    ax.scatter(sample, [y] * len(sample), color=color, alpha=0.58, s=19, linewidth=0)
                    ax.scatter(
                        median(sample),
                        y,
                        color=color,
                        s=59,
                        marker="D",
                        edgecolor="white",
                        lw=0.7,
                        zorder=4,
                    )
                    if name in ("distinct-1", "shared-8"):
                        stock = paired(control, key, name, mode)
                        ax.scatter(
                            median(stock), y - 0.105, color="#75818b", s=29, marker="x", linewidth=1.4
                        )
            ax.set_title(f"Linux x86-64 · VM {vm}", loc="left", fontsize=12, weight="bold")
            ax.set_yticks([-n for n in range(len(CASES))], CASES.values(), fontsize=9)
            ax.set_ylim(-5.57, 0.5)
            ax.set_xlabel(label, fontsize=9)
            ax.tick_params(axis="x", labelbottom=True)
            ax.grid(axis="x", alpha=0.19)
    fig.suptitle(
        "Hosted x86-64 shared-log comparisons and controls",
        x=0.026,
        y=0.97,
        ha="left",
        fontsize=19,
        weight="bold",
    )
    fig.text(
        0.026,
        0.911,
        "Candidate versus stock · 64-byte messages · saturation · green None · blue Required",
        fontsize=11,
    )
    fig.text(
        0.026,
        0.035,
        "Dots show six matched pairs and diamonds their median. Gray × marks the median when stock is compared with itself.",
        fontsize=9.5,
    )
    fig.subplots_adjust(left=0.163, right=0.984, bottom=0.12, top=0.845, wspace=0.49, hspace=0.55)
    fig.savefig(output / "linux-x86-pairs.png", dpi=155)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("metrics", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    plt.rcParams.update(
        {
            "font.family": "DejaVu Sans",
            "axes.spines.top": False,
            "axes.spines.right": False,
            "axes.spines.left": False,
            "font.size": 10,
        }
    )
    scaling(args.metrics, args.output)
    comparisons(args.metrics, args.output)


if __name__ == "__main__":
    main()
