"""Plot local QueueFull benchmark medians from the verified aggregate."""
import argparse
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D


GREEN = "#15735E"
BASELINE = dict(marker="o", facecolors="white", edgecolors=GREEN, linewidths=1.4)
CANDIDATE = dict(marker="o", facecolors=GREEN, edgecolors=GREEN, linewidths=1.1)
CASES = {"depth1": "1 slot, unpaced", "depth64": "64 slots, short unpaced",
         "depth64-long": "64 slots, long unpaced", "hosted": "Hosted macOS, short",
         "paced100k": "macOS ARM64, short", "paced100k-long": "macOS ARM64, long"}


def render(source, results):
    data = json.loads(source.read_text())
    cases = {row["case"]: row["metrics"] for row in data["mac"]}
    cases["hosted"] = data["hosted_paced"]["metrics"]
    figure, axes = plt.subplots(1, 3, figsize=(13.8, 4.3))
    figure.text(0.035, 0.95, "QueueFull return on macOS ARM64", va="top", fontsize=19, fontweight="bold")
    figure.text(0.035, 0.855, "Matched medians for 64-byte ephemeral messages",
                va="top", fontsize=10, color="#475569")
    unpaced = ("depth1", "depth64", "depth64-long")
    panels = [
        (unpaced, "verified_per_second", 1e6, "Unpaced completed throughput", "Million messages/s"),
        (unpaced, "delivery_p99_ns", 1e3, "Unpaced delivery p99", "Microseconds"),
        (("hosted", "paced100k", "paced100k-long"), "verified_per_second", 1e3,
         "Paced at 100k messages/s", "Thousand messages/s (zoomed)"),
    ]
    for axis, (keys, field, scale, title, xlabel) in zip(axes, panels):
        for y, name in enumerate(keys):
            metric = cases[name][field]
            stock, head = (metric[revision] / scale for revision in ("baseline", "candidate"))
            axis.plot([stock, head], [y - 0.075, y + 0.075], color="#94a3b8", lw=1.4)
            axis.scatter(stock, y - 0.075, s=55, **BASELINE, zorder=3)
            axis.scatter(head, y + 0.075, s=55, **CANDIDATE, zorder=3)
        axis.set_yticks(range(len(keys)), [CASES[key] for key in keys], fontsize=8.5)
        axis.set_ylim(len(keys) - 0.5, -0.5)
        axis.set_title(title, loc="left", fontsize=11, fontweight="bold")
        axis.set_xlabel(xlabel, fontsize=9)
        axis.grid(axis="x", color="#e2e8f0")
        axis.spines[["top", "right", "left"]].set_visible(False)
        axis.tick_params(axis="y", length=0)
    axes[0].set_xscale("log")
    axes[0].set_xticks([0.03, 0.1, 1, 5], ["0.03", "0.1", "1", "5"])
    axes[1].set_xlim(0, 34)
    axes[2].set_xlim(92, 100.6)
    axes[2].axvline(100, color="#cbd5e1", lw=1.2, linestyle="--")
    figure.legend(handles=[
        Line2D([], [], marker="o", color=GREEN, markerfacecolor="white", linestyle="none", label="Stock"),
        Line2D([], [], marker="o", color=GREEN, linestyle="none", label="Direct QueueFull return"),
    ], ncol=2, frameon=False, loc="lower center", bbox_to_anchor=(0.5, 0.02), fontsize=9)
    figure.subplots_adjust(left=0.15, right=0.985, bottom=0.2, top=0.74, wspace=0.92)
    figure.savefig(results, dpi=150, bbox_inches="tight", pad_inches=0.18)
    plt.close(figure)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path)
    parser.add_argument("chart", type=Path)
    arguments = parser.parse_args()
    render(arguments.summary, arguments.chart)
