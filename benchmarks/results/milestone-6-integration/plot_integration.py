"""Plot paired measurements reconstructed from the integration cohorts."""

import argparse
import json
from pathlib import Path

import matplotlib.pyplot as plt
from matplotlib.ticker import PercentFormatter


WORKLOADS = {
    "main-d1-p64": "1 destination, 64 B",
    "main-d2-p64": "2 destinations, 64 B",
    "main-d4-p256": "4 destinations, 256 B",
    "main-d8-p256": "8 destinations, 256 B",
    "credit-64": "Direct, 64 credits",
}
PROFILES = {
    "nanomsg": ("nanomsg", "#b3550a", "^", -0.19),
    "native-none": ("Angaria None", "#15735e", "s", 0.0),
    "public-send-recorded": ("Angaria None", "#15735e", "s", 0.0),
    "native-required": ("Angaria Required", "#176db2", "o", 0.19),
    "public-send-acknowledged": ("Angaria Required", "#176db2", "o", 0.19),
}
METRICS = (
    ("verified_logical_publications_per_second", "completed_messages_per_second"),
    ("producer_to_last_delivery_p99_ns", "producer_to_delivery_p99_ns"),
)


def plot_host(axes, evidence, host):
    for column, (fanout_metric, direct_metric) in enumerate(METRICS):
        ax = axes[column]
        ax.axvline(0, color="#9099aa", lw=0.8)
        ax.grid(axis="x", color="#e5e9ee", linewidth=0.7)
        ax.set_axisbelow(True)
        ax.set_yticks(range(len(WORKLOADS)), list(WORKLOADS.values()))
        positions = {workload: position for position, workload in enumerate(WORKLOADS)}
        for rows, metric in ((evidence["publishing"], fanout_metric), (evidence["direct_ipc"], direct_metric)):
            for row in rows:
                case = row["case"]
                if case not in positions or row.get("cohort", "") not in ("", "small-fanout", "wide-fanout"):
                    continue
                label, color, marker, offset = PROFILES[row["profile"]]
                change = row["metrics"][metric]["paired_change_percent"]
                median = change["median"]
                ax.errorbar(
                    median, positions[case] + offset,
                    xerr=[[median - change["min"]], [change["max"] - median]],
                    fmt=marker, markersize=4, elinewidth=1.4, color=color, label=label,
                )
        ax.invert_yaxis()
        if column == 1:
            ax.set_xscale("symlog", linthresh=20)
        ax.xaxis.set_major_formatter(PercentFormatter(xmax=100, decimals=0))
        ax.tick_params(axis="x", labelbottom=True)
        ax.spines[["top", "right"]].set_visible(False)
        metric_title = ("Verified throughput", "Delivery p99")[column]
        ax.set_title(f"{host} · {metric_title}", loc="left", fontweight="bold")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mac", type=Path, required=True)
    parser.add_argument("--neo", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()

    figure, axes = plt.subplots(2, 2, figsize=(12, 6.2), sharex="col", constrained_layout=True)
    neo = json.loads(args.neo.read_text())
    mac = json.loads(args.mac.read_text())
    plot_host(axes[0], neo, "Neo")
    plot_host(axes[1], mac, "Mac Studio")
    p99_ranges = [
        row["metrics"][metric]["paired_change_percent"]
        for evidence in (neo, mac)
        for rows, metric in zip((evidence["publishing"], evidence["direct_ipc"]), METRICS[1])
        for row in rows
    ]
    axis_min = min(change["min"] for change in p99_ranges)
    axis_max = max(change["max"] for change in p99_ranges)
    axes[0, 1].set_xlim(min(-20, axis_min * 1.1), max(20, axis_max * 1.3))
    handles, labels = axes[0, 0].get_legend_handles_labels()
    legend = dict(zip(labels, handles))
    labels = ("Angaria Required", "Angaria None", "nanomsg")
    figure.legend([legend[label] for label in labels], labels, loc="outside lower center", ncols=3, frameon=False)
    figure.suptitle("Milestone 6 integration against staging · paired change", fontsize=15)
    figure.savefig(args.output, dpi=155)


if __name__ == "__main__":
    main()
