"""Plot per-pair hosted measurements and stock-versus-stock controls."""

import argparse
import json
from pathlib import Path
from statistics import median

from figures import CASES as NATIVE_CASES, MODES, changes, plt
from matplotlib.lines import Line2D
from matplotlib.ticker import FixedLocator, PercentFormatter

CASES = {**NATIVE_CASES, "distinct-2-paced": "2 distinct · paced"}
HOSTS = {1: "VM 1 · AMD EPYC", 2: "VM 2 · Intel Xeon"}
FIGURES = {
    "linux-x86-throughput-latency.png": (
        "Linux x86-64 empty-input cache qualification",
        (("completed_per_second", "Completed throughput", "higher"),
         ("primary_delivery_p99_ns", "Primary-input delivery p99", "lower")),
    ),
    "linux-x86-consumer-cpu.png": (
        "Linux x86-64 consumer CPU and worst-input latency",
        (("consumer_cpu_ns_per_message", "Consumer CPU per completion", "lower"),
         ("worst_delivery_p99_ns", "Worst-input delivery p99", "lower")),
    ),
}


def read(data, vm, cohort):
    return json.loads((data / f"x86-vm-{vm}-{cohort}.json").read_text())["rows"]


def render(data, output, title, columns):
    fig, axes = plt.subplots(2, 2, figsize=(12.7, 7.7))
    for vm in (1, 2):
        formal = read(data, vm, "formal")
        control = read(data, vm, "control")
        for ax, (metric, label, direction) in zip(axes[vm - 1], columns, strict=True):
            for i, name in enumerate(CASES):
                for mode, (_, color) in MODES.items():
                    y = -i + (0.14 if mode == "rr-none" else -0.14)
                    values = changes(formal, name, mode, metric)
                    ax.hlines(y, min(values), max(values), color=color, alpha=0.35, lw=1)
                    ax.scatter(values, [y] * len(values), color=color, alpha=0.51, s=18, linewidth=0)
                    ax.scatter(median(values), y, color=color, s=50, marker="D",
                               edgecolors="white", linewidth=0.7, zorder=3)
                    stock = changes(control, name, mode, metric)
                    if stock:
                        ax.scatter(median(stock), y + 0.06, color="#626e78", marker="x", s=25,
                                   linewidths=1.2, zorder=4)
            ax.set_yticks([-i for i in range(len(CASES))], list(CASES.values()), fontsize=9)
            ax.set_ylim(-5.49, 0.49)
            ax.set_xscale("symlog", linthresh=10)
            lo, hi = ax.get_xlim()
            ticks = (5, 10, 30, 100) if hi - lo > 32 else (2, 5, 10, 20)
            positions = [*(-tick for tick in reversed(ticks)), 0, *ticks]
            ax.xaxis.set_major_locator(FixedLocator([value for value in positions if lo <= value <= hi]))
            ax.xaxis.set_major_formatter(PercentFormatter(xmax=100, decimals=0))
            ax.set_title(f"{HOSTS[vm]} / {label}", loc="left", weight="bold", fontsize=11)
            ax.set_xlabel(f"Candidate versus stock · {direction} is better", fontsize=9)
            ax.tick_params(axis="y", length=0)
            ax.grid(axis="x", alpha=0.23)
            ax.axvline(0, color="#626e78", lw=0.9)
    fig.suptitle(title, x=0.03, y=0.977, fontsize=18, ha="left", weight="bold")
    fig.text(0.03, 0.918, "RoundRobin · 64-byte payloads · pinned actors · six pairs per measured cell", fontsize=10.5)
    handles = [Line2D([0], [0], color=c, marker="D", lw=0, label=n) for n, c in MODES.values()]
    handles.append(Line2D([0], [0], color="#626e78", marker="x", lw=0, label="Stock vs stock median"))
    fig.legend(handles=handles, loc="lower left", bbox_to_anchor=(0.024, 0.048), ncol=3, frameon=False)
    fig.text(0.03, 0.035, "Dots show individual pairs and diamonds show their median. "
             "The scale compresses changes beyond ±10%.", fontsize=9)
    fig.subplots_adjust(left=0.156, right=0.98, top=0.85, bottom=0.155, wspace=0.48, hspace=0.56)
    fig.savefig(output, dpi=150)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    plt.rcParams.update({
        "font.family": "DejaVu Sans", "axes.spines.top": False, "axes.spines.right": False,
        "axes.spines.left": False, "font.size": 10,
    })
    for file, (title, columns) in FIGURES.items():
        render(args.data, args.output / file, title, columns)
