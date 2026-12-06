#!/usr/bin/env python3
"""Plot ordinary IPC integration metrics reconstructed from original samples."""

import argparse
import json
from pathlib import Path
import sys

sys.dont_write_bytecode = True
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "milestone-8-final-qualification"))

REVISIONS = (
    ("base", "0.8.6 staging", "o", False),
    ("head", "0.8.7 integration", "D", True),
)


def render(summary, output):
    from plot_qualification import HOSTS, INK, METRICS, PROFILES, decorate, draw_summary, plt, style_axis

    figure, axes = plt.subplots(2, 2, figsize=(11.5, 7.1), sharex="col")
    figure.subplots_adjust(left=0.18, right=0.955, bottom=0.16, top=0.81, wspace=0.20, hspace=0.37)
    labels = [label for _, label, _ in PROFILES]
    for row, (key, host) in enumerate(HOSTS):
        profiles = summary["hosts"][key]["ordinary"]["profiles"]
        axes[row, 0].set_title(host, loc="left", fontweight="bold", color=INK)
        for column, (metric, xlabel, divisor) in enumerate(METRICS):
            axis = axes[row, column]
            style_axis(axis, labels if column == 0 else [""] * len(labels), xlabel if row == 1 else None)
            for position, (profile, _, color) in enumerate(PROFILES):
                for index, (revision, _, marker, filled) in enumerate(REVISIONS):
                    draw_summary(axis, profiles[profile][revision][metric], position + (index - 0.5) * 0.35,
                                 divisor, color, marker, filled)
    decorate(figure, "Milestone 8 integration",
             "64-byte direct IPC · six matched rounds per host · 64 Queue credits for Angaria", REVISIONS, INK)
    figure.savefig(output, dpi=170)
    plt.close(figure)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    render(json.loads(options.summary.read_text()), options.output)


if __name__ == "__main__":
    main()
