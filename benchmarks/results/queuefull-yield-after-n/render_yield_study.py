#!/usr/bin/env python3
"""Summarize matched QueueFull yield-interval attempts after raw replay."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D

LANES = {
    "n1": "N = 1", "n2": "N = 2", "n3": "N = 3", "n4": "N = 4",
    "n1-repeat": "N = 1 repeat", "pr-direct": "PR direct yield", "milestone-base": "Milestone 10 base",
}
SCALES = {
    "throughput": ("Completed throughput (Mmsg/s)", 1_000_000),
    "delivery_p50_ns": ("Delivery p50 (µs)", 1000),
    "delivery_p99_ns": ("Delivery p99 (µs)", 1000),
    "producer_cpu_ns": ("Producer CPU (ns per delivery)", 1),
    "retries": ("QueueFull retries per delivery", 16384),
    "inferred_yields": ("Yields per delivery, inferred", 16384),
    "scheduled_p99_ns": ("Scheduled delivery p99 (µs)", 1000),
}
HOSTS = {"macos-arm64": "macOS ARM64", "linux-arm64": "Linux ARM64"}
CASES = {"depth1": "One credit, saturation", "depth64": "64 credits, saturation",
         "paced64": "64 credits, 100,000 offers/s"}
PLOT_METRICS = ("throughput", "delivery_p99_ns", "producer_cpu_ns", "retries", "inferred_yields", "delivery_p50_ns")
plt.rcParams.update({"svg.hashsalt": "angaria-yield-after-n", "svg.fonttype": "none",
                     "axes.spines.top": False, "axes.spines.right": False, "font.size": 10})


def groups(document):
    cells = {}
    for row in json.loads(document.read_text()):
        request = row["request"]
        cell = cells.setdefault((request["case"], request["lane"]), {})
        assert request["round"] not in cell
        cell[request["round"]] = row["metrics"]
    assert set(cells) == {(case, lane) for case in CASES for lane in LANES}
    for (case, _), rounds in cells.items():
        assert set(rounds) == set(range(1, 15 if case == "depth1" else 8))
    return cells


def values(cells, case, lane, key):
    return [sample[key] for _, sample in sorted(cells[case, lane].items())]


def pair(cells, case, lane, key, percent):
    base = values(cells, case, "n1", key)
    current = values(cells, case, lane, key)
    if percent:
        return [100 * (b / a - 1) for a, b in zip(base, current) if a > 0]
    return [(b - a) / SCALES[key][1] for a, b in zip(base, current)]


def number(cells, case, lane, key):
    return median(values(cells, case, lane, key)) / SCALES[key][1]


def plot(output, platform, cells, preview):
    fig, axes = plt.subplots(2, 3, layout="constrained", figsize=(14.8, 7.0))
    fig.suptitle(f"{HOSTS[platform]} – one-credit QueueFull under saturation", fontsize=16, fontweight="bold")
    for panel, key in zip(axes.flat, PLOT_METRICS):
        label, scale = SCALES[key]
        for index, lane in enumerate(LANES):
            trials = [value / scale for value in values(cells, "depth1", lane, key)]
            color = "#15735E" if lane in ("n1", "n2", "n3", "n4") else "#63717D"
            panel.scatter(trials, [index] * len(trials), s=20, color=color, alpha=0.28, edgecolors="none")
            panel.scatter([median(trials)], [index], s=57, color=color, marker="D",
                          edgecolors="white", linewidths=0.45, zorder=3)
        panel.set_yticks(range(len(LANES)), list(LANES.values()))
        panel.invert_yaxis()
        panel.set_xlabel(label)
        panel.grid(axis="x", alpha=0.22)
    fig.legend(handles=[Line2D([0], [0], color="#15735E", alpha=0.35, marker="o", linestyle="none",
                               label="Matched attempt"),
                        Line2D([0], [0], color="#15735E", marker="D", linestyle="none", label="Median")],
               loc="outside lower center", ncols=2, frameon=False)
    path = output / f"yield-after-n-{platform}.svg"
    fig.savefig(path, metadata={"Date": None})
    path.write_text("\n".join(line.rstrip() for line in path.read_text().splitlines()) + "\n")
    if preview:
        fig.savefig(preview / f"yield-after-n-{platform}.png", dpi=100)
    plt.close(fig)


def csv_results(output, measurements):
    with (output / "yield-after-n-cells.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["platform", "workload", "lane", "metric", "unit", "median", "minimum", "maximum",
                         "paired_change_vs_n1", "change_unit", "pairs"])
        for slug, cells in measurements.items():
            for case in CASES:
                for lane in LANES:
                    for key, (label, scale) in SCALES.items():
                        if key == "scheduled_p99_ns" and case != "paced64":
                            continue
                        measured = [value / scale for value in values(cells, case, lane, key)]
                        percent = key in ("throughput", "producer_cpu_ns")
                        changed = pair(cells, case, lane, key, percent)
                        writer.writerow([HOSTS[slug], CASES[case], LANES[lane], key, label,
                                         *[f"{value:.8g}" for value in (median(measured), min(measured), max(measured))],
                                         f"{median(changed):.8g}", "percent" if percent else label, len(measured)])


def markdown(output, measurements):
    lines = ["# QueueFull yield cadence experiment", "",
             "The benchmark tries N = 1, 2, 3, and 4 with the same worker and the same short-diagnostic PR runtime at `f8e64a5`. A persistent counter calls the scheduler yield function after every Nth QueueFull result. It counts rejections across publications and through warmup. The ordinary PR worker and the ordinary Milestone 10 base `2a6306e` each yield on every QueueFull. The N = 1 repeat uses the same probe binary and workload options in a separate attempt.", "",
             "[Paired CSV and ranges](yield-after-n-cells.csv) · [Archive and replay](ARCHIVE.md)", "",
             "Each measured attempt verified 16,384 64-byte deliveries after 2,048 warmup messages. One-credit cells ran 14 interleaved rounds per host. Each of the 64-credit checks ran seven rounds. Linux used producer CPU 120, consumer CPU 121, and coordinator CPU 122. macOS used native scheduling. Producer CPU counts process CPU time per measured delivery. Yield counts are derived from verified retries and the counter phase at the end of warmup.", "",
             "Throughput and CPU changes are medians of within-round percentages versus N = 1. Latency values are absolute per-attempt p99 medians. At these latencies, a 0 µs macOS sample can occur when both timestamps land on the same clock increment.", ""]
    lines += ["## One-credit results", "",
              "- macOS ARM64 had higher throughput in every paired round at N = 2, 3, and 4. N = 4 led at +15.10% versus N = 1, with 13.11% lower producer CPU per delivery and 56.58% fewer inferred yields. Delivery p99 was 1 µs for all four settings. N = 4 was +13.04% against the exact direct-yield PR worker and +7.67% against the Milestone 10 base by paired medians.",
              "- Linux ARM64 throughput changed by −2.24%, −1.03%, and −0.28% at N = 2, 3, and 4. N = 4 matched the −0.28% same-binary control shift and changed delivery p99 from 2.16 to 2.12 µs. Its producer CPU per delivery changed by +0.28%.",
              "- The 64-credit controls usually saw zero backpressure. All paced settings sustained 100,000 messages/s at the measurement precision. Those controls give limited information about yield cadence because the retry loop seldom ran.",
              "", "Fewer scheduler yields can reduce CPU consumed by a one-credit retry loop even as its number of rejected sends rises. The measured throughput benefit depends on the host. N = 4 is the most promising setting for the measured macOS workload. The benchmark defaults to N = 1.", ""]
    for slug, cells in measurements.items():
        lines += [f"## {HOSTS[slug]}", "",
                  f"![One-credit throughput, latency, CPU, retries, and yields on {HOSTS[slug]}](yield-after-n-{slug}.svg)", ""]
        for case, title in CASES.items():
            lines += [f"### {title}", "",
                      "| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |",
                      "| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
            for lane, label in LANES.items():
                throughput = number(cells, case, lane, "throughput")
                p99 = number(cells, case, lane, "delivery_p99_ns")
                cpu = number(cells, case, lane, "producer_cpu_ns")
                retries = number(cells, case, lane, "retries")
                yields = number(cells, case, lane, "inferred_yields")
                throughput_change = median(pair(cells, case, lane, "throughput", True))
                cpu_change = median(pair(cells, case, lane, "producer_cpu_ns", True))
                lines.append(f"| {label} | {throughput:.4f} | {throughput_change:+.2f}% | {p99:.2f} | "
                             f"{cpu:.1f} | {cpu_change:+.2f}% | {retries:.3f} | {yields:.3f} |")
            lines.append("")
    (output / "REPORT.md").write_text("\n".join(lines).rstrip() + "\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for argument in ("macos", "linux", "output"):
        parser.add_argument(argument, type=Path)
    parser.add_argument("--preview", type=Path)
    options = parser.parse_args()
    data = dict(zip(HOSTS, (groups(options.macos), groups(options.linux))))
    for slug, cohort in data.items():
        plot(options.output, slug, cohort, options.preview)
    csv_results(options.output, data)
    markdown(options.output, data)
