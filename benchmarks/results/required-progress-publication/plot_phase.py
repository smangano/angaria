"""Render the per-completion Required progress profile from the verified phase summary."""

import argparse
import json
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.patches import Patch


def draw(summary, destination):
    period = summary["sample_period_user_cycles"]
    categories = [
        ("encode_image", "Encode recovery image", "#0e7490"),
        ("install", "Install working rows", "#e8a03f"),
        ("publish", "Other publication work", "#5475a8"),
        ("outside_publication", "Other issue or ACK work", "#afb8bd"),
    ]
    figure, axes = plt.subplots(1, 2, figsize=(9.8, 4.25), sharex=True, sharey=True)
    figure.subplots_adjust(left=0.13, right=0.94, bottom=0.32, top=0.77, wspace=0.2)
    for ax, shape, title in zip(axes, ("fixed-64", "mixed"), ("64-byte payload", "Mixed 64–1,024 bytes")):
        cell = summary["cells"][f"record-recover-required-{shape}-precomputed"]
        scale = period / cell["completed"]
        for y, phase in ((1, "issue"), (0, "acknowledge")):
            left = 0
            for tag, _, color in categories:
                width = cell["exclusive"][phase].get(tag, 0) * scale
                ax.barh(y, width, left=left, height=0.49, color=color)
                left += width
            ax.text(left + 11, y, f"{left:.0f}", va="center", fontweight="bold", fontsize=10)
        ax.set_title(title, loc="left", fontsize=12, pad=7)
        ax.set_xlim(0, 850)
        ax.set_xticks([0, 200, 400, 600, 800])
        ax.set_yticks([1, 0], ["Issue", "Acknowledge"])
        ax.set_ylim(-0.51, 1.51)
        ax.grid(axis="x", color="#dce1e4", zorder=0)
        ax.set_axisbelow(True)
        ax.tick_params(length=0, labelsize=9)
        for spine in ax.spines.values():
            spine.set_visible(False)
    figure.suptitle(
        "Neo consumer CPU in Required progress operations", x=0.055, y=0.97, ha="left", fontsize=15, fontweight="bold"
    )
    figure.text(0.13, 0.208, "Estimated user cycles per verified delivery", fontsize=10)
    figure.legend(
        [Patch(facecolor=color) for _, _, color in categories],
        [label for _, label, _ in categories],
        loc="lower left",
        bbox_to_anchor=(0.12, 0.037),
        ncol=2,
        fontsize=9,
        frameon=False,
    )
    figure.savefig(destination, dpi=165, facecolor="white")
    plt.close(figure)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path)
    parser.add_argument("figure", type=Path)
    args = parser.parse_args()
    draw(json.loads(args.summary.read_text()), args.figure)
