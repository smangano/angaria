"""Plot one-slot QueueFull medians on dedicated Linux ARM64 and the hosted ARM64 runner."""
import argparse
import json
from pathlib import Path

from render import BASELINE, CANDIDATE, GREEN, Line2D, plt


def render(source, output):
    data = json.loads(source.read_text())
    neo = next(row for row in data["neo"] if row["case"] == "depth1")
    cohorts = [neo["metrics"], data["hosted_pressure"]["metrics"]]
    figure, axes = plt.subplots(1, 2, figsize=(10, 3.35))
    figure.text(0.04, 0.95, "QueueFull under one-slot backpressure", va="top", fontsize=17, fontweight="bold")
    figure.text(0.04, 0.82, "Matched medians for 64-byte ephemeral messages on Linux ARM64",
                va="top", fontsize=9.5, color="#475569")
    panels = [
        ("verified_per_second", 1_000, "Completed throughput", "Thousand messages/s"),
        ("delivery_p99_ns", 1_000, "Delivery p99", "Microseconds"),
    ]
    for axis, (field, scale, title, xlabel) in zip(axes, panels):
        for y, metrics in enumerate(cohorts):
            stock, head = (metrics[field][revision] / scale for revision in ("baseline", "candidate"))
            axis.plot([stock, head], [y, y], color="#94a3b8", lw=1.4)
            axis.scatter(stock, y, s=62, **BASELINE, zorder=3)
            axis.scatter(head, y, s=62, **CANDIDATE, zorder=3)
        axis.set_yticks([0, 1], ["Dedicated ARM64", "Hosted ARM64"], fontsize=9)
        axis.set_ylim(1.45, -0.45)
        axis.set_title(title, loc="left", fontsize=11, fontweight="bold")
        axis.set_xlabel(xlabel, fontsize=9)
        axis.grid(axis="x", color="#e2e8f0")
        axis.spines[["top", "right", "left"]].set_visible(False)
        axis.tick_params(axis="y", length=0)
    figure.legend(handles=[
        Line2D([], [], marker="o", color=GREEN, markerfacecolor="white", linestyle="none", label="Stock"),
        Line2D([], [], marker="o", color=GREEN, linestyle="none", label="Direct QueueFull return"),
    ], ncol=2, frameon=False, loc="lower center", bbox_to_anchor=(0.5, 0.012), fontsize=9)
    figure.subplots_adjust(left=0.14, right=0.97, bottom=0.23, top=0.69, wspace=0.53)
    figure.savefig(output, dpi=150, bbox_inches="tight", pad_inches=0.18)
    plt.close(figure)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path)
    parser.add_argument("chart", type=Path)
    arguments = parser.parse_args()
    render(arguments.summary, arguments.chart)
