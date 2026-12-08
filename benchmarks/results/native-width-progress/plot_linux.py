"""Plot the per-pair Linux transport changes for each independent x86-64 VM."""

import argparse
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
from matplotlib import pyplot as plt
from matplotlib.lines import Line2D

ROWS = (
    ("fixed-saturated", "Required · 64 B"),
    ("mixed-saturated", "Required · mixed"),
    ("none-control", "None · 64 B"),
    ("aa-control", "Stock / stock · Required"),
)


def draw(cohorts, output):
    colors = {
        "recover-required": "#176DB2",
        "recover-none": "#15735E",
        "control": "#737a80",
    }
    fig, axes = plt.subplots(
        1, 2, figsize=(10.3, 2.6 + 1.35 * len(cohorts)), sharey=True
    )
    fig.subplots_adjust(top=0.79, bottom=0.18, left=0.27, right=0.97, wspace=0.15)
    for col, (ax, title) in enumerate(
        zip(
            axes,
            (
                "Verified throughput · higher is faster",
                "Offer-to-completion p99 · lower is faster",
            ),
        )
    ):
        ticks, labels = [], []
        for cohort_index, (name, result) in enumerate(cohorts):
            base = (len(cohorts) - 1 - cohort_index) * 5
            for row_index, (case, text) in enumerate(ROWS):
                y = base + 3 - row_index
                ticks.append(y)
                labels.append(text)
                key = (
                    "completed_per_s"
                    if col == 0
                    else ("delivery_p99_us" if case == "none-control" else "ack_p99_us")
                )
                m = result["transport"][case][key]
                color = colors[
                    "control"
                    if case == "aa-control"
                    else "recover-none"
                    if case == "none-control"
                    else "recover-required"
                ]
                values = m["paired_pct"]
                offsets = [
                    (-0.12 + 0.24 * i / (len(values) - 1)) for i in range(len(values))
                ]
                ax.scatter(
                    values,
                    [y + i for i in offsets],
                    s=14,
                    edgecolors=color,
                    facecolors="white",
                    zorder=2,
                )
                ax.scatter(
                    m["median_paired_pct"], y, marker="D", s=40, color=color, zorder=3
                )
            if col == 0:
                ax.text(
                    -0.71,
                    base + 3.65,
                    name,
                    transform=ax.get_yaxis_transform(),
                    fontweight="bold",
                    fontsize=10,
                )
        ax.set_yticks(ticks, labels)
        ax.set_ylim(-0.55, (len(cohorts) - 1) * 5 + 4.1)
        ax.set_title(title, loc="left", fontsize=10, fontweight="bold")
        ax.set_xlabel("Paired change (%)")
        ax.axvline(0, color="#777777", lw=0.9)
        ax.grid(axis="x", alpha=0.2)
        ax.spines[["top", "right", "left"]].set_visible(False)
        ax.tick_params(axis="y", length=0)
    fig.suptitle(
        "Saturated message transport on Linux x86-64",
        x=0.028,
        y=0.97,
        ha="left",
        fontsize=17,
        fontweight="bold",
    )
    fig.legend(
        handles=[
            Line2D(
                [],
                [],
                ls="",
                marker=marker,
                markeredgecolor="#384450",
                markerfacecolor=fill,
                label=label,
            )
            for marker, fill, label in (
                ("o", "white", "Individual pair"),
                ("D", "#384450", "Median of six pairs"),
            )
        ],
        bbox_to_anchor=(0.017, 0.91),
        loc="upper left",
        ncol=2,
        frameon=False,
    )
    fig.text(
        0.028,
        0.05,
        "Completion ends at acknowledgment in Required and at receipt in None. Each VM compared both builds at 64 Queue credits.",
        fontsize=9,
    )
    fig.savefig(output, dpi=160)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("output", type=Path)
    parser.add_argument(
        "--cohort", nargs=2, action="append", required=True, metavar=("LABEL", "JSON")
    )
    args = parser.parse_args()
    draw(
        [(name, json.loads(Path(source).read_text())) for name, source in args.cohort],
        args.output,
    )
