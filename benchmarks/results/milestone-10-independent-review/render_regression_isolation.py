#!/usr/bin/env python3
"""Plot the independently replayed PR #133 regression isolation cohorts."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

plots = {
    "macos-regression-isolation.svg": (
        "macOS ARM64 – one-credit ephemeral QueueFull",
        [
            ("Completed throughput change (%)", "throughput", True, [
                ("mac", "one-credit", "base", "head", "Base → PR"),
                ("mac", "one-credit", "base", "base-short", "Add short diagnostics to base"),
                ("mac", "one-credit", "head-long", "head", "Reapply short diagnostics on PR"),
                ("mac", "one-credit", "base", "base-control", "Base vs. itself"),
                ("mac", "one-credit", "head", "head-rebuilt", "PR vs. identical rebuild"),
            ]),
            ("Producer retry-count change (%)", "retries", True, [
                ("mac", "one-credit", "base", "head", "Base → PR"),
                ("mac", "one-credit", "base", "base-short", "Add short diagnostics to base"),
                ("mac", "one-credit", "head-long", "head", "Reapply short diagnostics on PR"),
                ("mac", "one-credit", "base", "base-control", "Base vs. itself"),
                ("mac", "one-credit", "head", "head-rebuilt", "PR vs. identical rebuild"),
            ]),
        ],
    ),
    "linux-regression-isolation.svg": (
        "Linux ARM64 – 64-byte recorded None delivery p99",
        [
            ("Paired p99 change (µs)", "delivery_p99_ns", False, [
                ("linux", "saturated", "base", "head", "PR at saturation"),
                ("linux", "saturated", "base", "base-control", "Same-binary base at saturation"),
                ("linux", "reversed", "base", "head", "PR with CPU roles reversed"),
                ("linux", "eight-credits", "base", "head", "PR at eight credits"),
                ("linux", "paced", "base", "head", "PR at 100,000 offers/s"),
                ("layout", "layout-saturated", "base", "base-pad64", "Same base code + 64 B link padding"),
                ("layout", "layout-saturated", "base", "base-pad4096", "Same base code + 4,096 B link padding"),
            ]),
            ("Paired p99 change (µs)", "delivery_p99_ns", False, [
                ("pressure", "pressure-saturated", "base", "head", "Base → PR"),
                ("pressure", "pressure-saturated", "base", "base-catalog", "Add shared catalog to base"),
                ("pressure", "pressure-saturated", "head-private", "head", "Add shared catalog on PR"),
                ("pressure", "pressure-saturated", "base", "base-pressure", "Add pressure refactor to base"),
                ("pressure", "pressure-saturated", "head-legacy-pressure", "head", "Add pressure refactor on PR"),
                ("pressure", "pressure-saturated", "head-private-legacy-pressure", "head-private",
                 "Add pressure refactor on PR with private catalog"),
            ]),
        ],
    ),
}


def load(path):
    attempts = {}
    for row in json.loads(path.read_text()):
        item = row["request"]
        key = item["group"], item["lane"]
        attempts.setdefault(key, {})[item["round"]] = row["metrics"]
    return attempts


def comparison(data, request, metric, percent):
    study, group, baseline, result, _ = request
    base, head = (data[study][group, lane] for lane in (baseline, result))
    assert set(base) == set(head)
    pairs = [(base[round_number][metric], head[round_number][metric]) for round_number in sorted(base)]
    if percent:
        return [100 * (b / a - 1) for a, b in pairs]
    return [(b - a) / 1000 for a, b in pairs]


def render(output, data, preview):
    plt.rcParams.update({"svg.hashsalt": "angaria-pr133-regression", "svg.fonttype": "none",
                         "axes.spines.top": False, "axes.spines.right": False, "font.size": 10})
    with (output / "regression-isolation-pairs.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["study", "workload", "base_variant", "candidate_variant", "metric",
                         "unit", "round", "paired_change"])
        for name, (title, panels) in plots.items():
            figure, axes = plt.subplots(len(panels), 1, layout="constrained", figsize=(9.3, 6.1))
            figure.suptitle(title, fontsize=15, fontweight="bold")
            for axis, (measure, metric, percent, requests) in zip(axes, panels):
                for index, request in enumerate(requests):
                    measured = comparison(data, request, metric, percent)
                    for round_number, change in enumerate(measured, 1):
                        writer.writerow([*request[:4], metric, "percent" if percent else "us",
                                         round_number, f"{change:.8g}"])
                    first_label = index == 0
                    axis.scatter(measured, [index] * len(measured), s=24, color="#73828E",
                                 alpha=0.56, label="Each paired round" if first_label else None)
                    axis.scatter([median(measured)], [index], marker="D", s=54, color="#15735E",
                                 edgecolor="white", zorder=3, label="Paired median" if first_label else None)
                axis.axvline(0, linewidth=1, linestyle=":", color="#89949E")
                axis.set_yticks(range(len(requests)), [choice[-1] for choice in requests])
                axis.invert_yaxis()
                axis.set_xlabel(measure)
                axis.grid(axis="x", alpha=0.25)
            handles, labels = axes[0].get_legend_handles_labels()
            figure.legend(handles, labels, loc="outside lower center", ncols=2, frameon=False)
            path = output / name
            figure.savefig(path, metadata={"Date": None})
            path.write_text("\n".join(line.rstrip() for line in path.read_text().splitlines()) + "\n")
            if preview:
                figure.savefig(preview / name.replace(".svg", ".png"), dpi=108)
            plt.close(figure)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("mac", "linux", "layout", "pressure", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--preview", type=Path)
    options = parser.parse_args()
    measurements = {kind: load(getattr(options, kind)) for kind in ("mac", "linux", "layout", "pressure")}
    render(options.output, measurements, options.preview)
