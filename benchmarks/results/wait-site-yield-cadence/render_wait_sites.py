#!/usr/bin/env python3
"""Render the wait-site experiments from independently replayed worker samples."""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D

HOSTS = ("macOS ARM64", "Linux ARM64")
LANES = ("n1", "n2", "n3", "n4", "n1-repeat")
TITLES = {
    "consumer": ("Ephemeral consumer polling", "ephemeral-consumer-poll"),
    "producer": ("Recorded application retries", "recorded-send-retry"),
    "runtime-receive": ("Timed runtime receive", "timed-runtime-receive"),
    "runtime-send": ("Native Spin send_wait", "native-spin-send-wait"),
}
CASE_NAMES = {
    "ephemeral-poll-one-producer1": "One credit, producer N = 1",
    "ephemeral-poll-one-producer4": "One credit, producer N = 4",
    "ephemeral-poll-64": "64 credits, producer N = 1",
    "recorded-retry-one-none": "Buffered, one credit, None",
    "recorded-retry-one-required": "Buffered, one credit, Required",
    "recorded-owning-retry-one-none": "Owning, one credit, None",
    "recorded-owning-retry-one-required": "Owning, one credit, Required",
    "recorded-retry-64-required": "Buffered, 64 credits, Required",
    "ephemeral-timed-sparse": "Ephemeral, sparse bursts",
    "recorded-timed-sparse-none": "Recorded None, sparse bursts",
    "recorded-timed-sparse-required": "Recorded Required, sparse bursts",
    "recorded-timed-saturated-none": "Recorded None, saturation",
    "native-spin-paced-one-none": "One credit, paced None",
    "native-spin-paced-one-required": "One credit, paced Required",
    "native-spin-saturated-64-required": "64 credits, saturated Required",
}
UNITS = {
    "throughput": ("kmsg/s", 1000), "delivery_p99_ns": ("µs", 1000),
    "producer_cpu_ns": ("ns/delivery", 1), "consumer_cpu_ns": ("ns/delivery", 1),
    "retries": ("count/attempt", 1), "empty_results": ("count/attempt", 1),
    "inferred_target_yields": ("count/attempt", 1), "burst_head_delivery_p99_ns": ("µs", 1000),
    "burst_head_scheduled_p99_ns": ("µs", 1000), "credit_upper_p99_ns": ("µs", 1000),
    "proven_credit_waits": ("count/attempt", 1),
}
MARKERS = ("o", "s", "^", "D")
plt.rcParams.update({"svg.hashsalt": "angaria-wait-sites", "svg.fonttype": "none",
                     "axes.spines.top": False, "axes.spines.right": False, "font.size": 9})


def load(path):
    results = {}
    metadata = {}
    for row in json.loads(path.read_text()):
        request = row["request"]
        case, lane, round_ = request["case"], request["lane"], request["round"]
        metadata[case] = (request["site"], request["profile"])
        rounds = results.setdefault(case, {}).setdefault(lane, {})
        assert round_ not in rounds
        rounds[round_] = row["metrics"]
    assert set(results) == set(CASE_NAMES)
    for trials in results.values():
        rounds = set(trials["n1"])
        assert set(trials) == set(LANES) and all(set(items) == rounds for items in trials.values())
    return results, metadata


def values(data, case, lane, key):
    return [row[key] for _, row in sorted(data[case][lane].items())]


def paired(data, case, lane, key, relative):
    values_ = values(data, case, lane, key)
    base = values(data, case, "n1", key)
    if relative:
        return [100 * (b / a - 1) for a, b in zip(base, values_)]
    return [(b - a) / UNITS[key][1] for a, b in zip(base, values_)]


def absolute(data, case, lane, key):
    return median(values(data, case, lane, key)) / UNITS[key][1]


def primary(case, site):
    if site == "runtime-receive" and "sparse" in case:
        return "burst_head_delivery_p99_ns"
    if site == "runtime-send" and "paced" in case:
        return "credit_upper_p99_ns"
    return "delivery_p99_ns"


def plot(output, preview, data, metadata):
    for site, (title, slug) in TITLES.items():
        cases = [case for case, info in metadata.items() if info[0] == site]
        figure, panels = plt.subplots(2, 3, figsize=(14, 1.45 * len(cases) + 3.0),
                                      layout="constrained", squeeze=False)
        figure.suptitle(title + " — paired changes versus N = 1", fontsize=16, fontweight="bold")
        for row, (host, measurements) in enumerate(zip(HOSTS, data)):
            for column, (description, default, relative) in enumerate((
                    ("Completed throughput (%)", "throughput", True), ("Primary p99 (µs)", None, False),
                    ("Active-side CPU per delivery (%)",
                     "consumer_cpu_ns" if site in ("consumer", "runtime-receive") else "producer_cpu_ns", True))):
                ax = panels[row][column]
                for index, case in enumerate(cases):
                    metric = default or primary(case, site)
                    color = "#176DB2" if metadata[case][1].endswith("required") else "#15735E"
                    for ordinal, (lane, shape) in enumerate(zip(LANES[1:], MARKERS)):
                        changes = paired(measurements, case, lane, metric, relative)
                        y = index + (ordinal - 1.5) * 0.17
                        paint = "#687784" if lane == "n1-repeat" else color
                        ax.plot([min(changes), max(changes)], [y, y], color=paint, alpha=0.40, lw=1.2)
                        ax.scatter(median(changes), y, color=paint, s=28, marker=shape, zorder=3)
                ax.axvline(0, color="#9BA6AE", ls=":", lw=1)
                ax.set_yticks(range(len(cases)), [CASE_NAMES[case] for case in cases] if column == 0 else [])
                ax.set_ylim(len(cases) - 0.5, -0.5)
                ax.set_title(host)
                ax.set_xlabel(description)
                ax.grid(axis="x", alpha=0.22)
        handles = [Line2D([0], [0], ls="none", marker=shape, color="#687784", label=label)
                   for shape, label in zip(MARKERS, ("N = 2", "N = 3", "N = 4", "N = 1 repeat"))]
        handles += [Line2D([0], [0], color=color, label=label) for color, label in
                    (("#15735E", "None / ephemeral"), ("#176DB2", "Required"))]
        figure.legend(handles=handles, loc="outside lower center", ncols=6, frameon=False)
        image = output / (slug + ".svg")
        figure.savefig(image, metadata={"Date": None})
        image.write_text("\n".join(line.rstrip() for line in image.read_text().splitlines()) + "\n")
        if preview:
            figure.savefig(preview / (slug + ".png"), dpi=95)
        plt.close(figure)


def write_csv(output, measurements):
    with (output / "paired-results.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["platform", "case", "lane", "metric", "unit", "base_median", "result_median",
                         "paired_median_change", "change_unit", "minimum_change", "maximum_change",
                         "positive_pairs", "negative_pairs", "total_pairs"])
        for host, data in zip(HOSTS, measurements):
            for case in CASE_NAMES:
                for metric in data[case]["n1"][1]:
                    if metric not in UNITS:
                        continue
                    relative = metric in ("throughput", "producer_cpu_ns", "consumer_cpu_ns")
                    for lane in LANES[1:]:
                        diffs = paired(data, case, lane, metric, relative)
                        unit = UNITS[metric][0]
                        writer.writerow([host, case, lane, metric, unit, f"{absolute(data, case, 'n1', metric):.8g}",
                                         f"{absolute(data, case, lane, metric):.8g}", f"{median(diffs):.8g}",
                                         "%" if relative else unit, f"{min(diffs):.8g}", f"{max(diffs):.8g}",
                                         sum(item > 0 for item in diffs), sum(item < 0 for item in diffs), len(diffs)])


def write_report(output, measurements, metadata):
    lines = ["# Yield cadence across Queue wait sites", "",
             "[Findings](FINDINGS.md) · [All paired metrics and ranges](paired-results.csv) · [Archive and replay](ARCHIVE.md)", "",
             "All settings use the same opt-in probe binary on each host. Each case varied one yield loop and held the other wait settings fixed. The N = 1 repeat uses the same binary and settings as the N = 1 control. The figure diamonds and other markers show within-round paired medians, with lines spanning the observed pair changes. The tables also show delivery p99 for every case.",
             "", "In the timed receive charts, primary p99 is first-message delivery p99 for a sparse burst and ordinary delivery p99 for saturation. In the native credit-wait charts, it is the upper bound from observed credit return to send acceptance in the one-credit paced cases and delivery p99 for the saturated case.", ""]
    for site, (title, slug) in TITLES.items():
        lines += [f"## {title}", "", f"![{title} throughput, p99, and CPU]({slug}.svg)", "",
                  "| Platform | Workload | Policy | Throughput (kmsg/s) | Throughput change | Delivery p99 (µs) | Primary p99 change (µs) | Active-side CPU change |",
                  "| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |"]
        for host, data in zip(HOSTS, measurements):
            for case in CASE_NAMES:
                if metadata[case][0] != site:
                    continue
                latency = primary(case, site)
                cpu = "consumer_cpu_ns" if site in ("consumer", "runtime-receive") else "producer_cpu_ns"
                for lane, label in zip(LANES, ("N = 1", "N = 2", "N = 3", "N = 4", "N = 1 repeat")):
                    cells = [f"{absolute(data, case, lane, 'throughput'):,.1f}",
                             f"{median(paired(data, case, lane, 'throughput', True)):+.2f}%",
                             f"{absolute(data, case, lane, 'delivery_p99_ns'):.2f}",
                             f"{median(paired(data, case, lane, latency, False)):+.2f}",
                             f"{median(paired(data, case, lane, cpu, True)):+.2f}%"]
                    lines.append("| " + " | ".join((host, CASE_NAMES[case], label, *cells)) + " |")
        lines.append("")
    (output / "REPORT.md").write_text("\n".join(lines).rstrip() + "\n")


def render_confirmation(path, output, preview):
    attempts = json.loads(path.read_text())
    lanes = ("n1", "n4", "n1-repeat")
    labels = ("N = 1", "N = 4", "N = 1 repeat")
    groups = {lane: [row["metrics"] for row in attempts if row["request"]["lane"] == lane] for lane in lanes}
    assert all(len(rows) == 15 for rows in groups.values())
    figure, panels = plt.subplots(1, 3, figsize=(12, 3.2), layout="constrained")
    figure.suptitle("macOS ARM64 — one-credit recorded None, owning-send confirmation",
                    fontsize=14, fontweight="bold")
    for ax, (key, label) in zip(panels, (("throughput", "Completed throughput (kmsg/s)"),
                                        ("delivery_p99_ns", "Delivery p99 (µs)"),
                                        ("producer_cpu_ns", "Producer CPU (ns per delivery)"))):
        for index, lane in enumerate(lanes):
            data = [row[key] / UNITS[key][1] for row in groups[lane]]
            paint = "#15735E" if lane == "n4" else "#687784"
            ax.scatter(data, [index] * len(data), color=paint, alpha=0.35, s=23)
            ax.scatter(median(data), index, color=paint, marker="D", s=52, edgecolors="white")
        ax.set_yticks(range(len(lanes)), labels)
        ax.set_ylim(len(lanes) - 0.5, -0.5)
        ax.set_xlabel(label)
        ax.grid(axis="x", alpha=0.22)
    image = output / "owning-confirmation.svg"
    figure.savefig(image, metadata={"Date": None})
    image.write_text("\n".join(line.rstrip() for line in image.read_text().splitlines()) + "\n")
    if preview:
        figure.savefig(preview / "owning-confirmation.png", dpi=95)
    plt.close(figure)
    with (output / "owning-confirmation.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["round", "lane", "completed_throughput_kmsg_per_s", "delivery_p99_us",
                         "producer_cpu_ns_per_delivery", "queue_full_retries"])
        for row in attempts:
            request, metrics = row["request"], row["metrics"]
            writer.writerow([request["round"], request["lane"], f"{metrics['throughput']/1000:.8g}",
                             f"{metrics['delivery_p99_ns']/1000:.8g}", f"{metrics['producer_cpu_ns']:.8g}",
                             metrics["retries"]])


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("mac", "linux", "output"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--preview", type=Path)
    parser.add_argument("--confirmation", type=Path, required=True)
    args = parser.parse_args()
    loaded = [load(path) for path in (args.mac, args.linux)]
    assert loaded[0][1] == loaded[1][1]
    data = [item[0] for item in loaded]
    plot(args.output, args.preview, data, loaded[0][1])
    write_csv(args.output, data)
    write_report(args.output, data, loaded[0][1])
    render_confirmation(args.confirmation, args.output, args.preview)
