"""Plot paired shared-log results with the benchmark's established mode colors."""

import argparse
import json
from pathlib import Path
from statistics import median

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D

HOSTS = {"mac": "Mac Studio", "neo": "Neo Linux ARM64"}
MODES = {"rr-none": ("None", "#15735E"), "rr-required": ("Required", "#176DB2")}
CASES = {
    "distinct-1": "1 input · distinct",
    "distinct-8": "8 inputs · distinct",
    "shared-2": "2 inputs · shared",
    "shared-4": "4 inputs · shared",
    "shared-8": "8 inputs · shared",
    "shared-8-skewed": "8 inputs · shared, skewed",
}


def read(path, host, cohort):
    return json.loads((path / f"{host}-{cohort}.json").read_text())["rows"]


def picked(rows, key, name, mode, arm):
    return {
        r["round"]: r["metrics"][key]
        for r in rows
        if r["name"] == name and r["profile"] == mode and r["arm"] == arm
    }


def paired(rows, key, name, mode):
    stock = picked(rows, key, name, mode, "stock")
    candidate = picked(rows, key, name, mode, "candidate")
    assert set(stock) == set(candidate)
    return [100 * (candidate[n] / stock[n] - 1) for n in sorted(stock)]


def scaling(data, out):
    fig, axes = plt.subplots(2, 3, figsize=(12.7, 7.65))
    columns = (
        ("completed_per_second", "Completed throughput", "Throughput (kmsg/s)", 1000),
        ("worst_delivery_p99_ns", "Worst-input delivery p99", "Latency (µs, log scale)", 1000),
        ("consumer_cpu_ns_per_message", "Consumer CPU per completion", "CPU time (µs/message)", 1000),
    )
    for i, (host, label) in enumerate(HOSTS.items()):
        rows = read(data, host, "formal")
        for j, (key, title, axis, scale) in enumerate(columns):
            ax = axes[i, j]
            for m, (_, color) in MODES.items():
                for arm, line in (("stock", "--"), ("candidate", "-")):
                    series = [list(picked(rows, key, f"shared-{n}", m, arm).values()) for n in (2, 4, 8)]
                    x = [
                        n + (jitter if m == "rr-none" else -jitter)
                        for n, jitter in ((0, 0.04), (1, 0.04), (2, 0.04))
                    ]
                    ax.plot(
                        x,
                        [median(v) / scale for v in series],
                        line,
                        color=color,
                        lw=2,
                        marker="D",
                        markersize=6,
                        markeredgecolor="white",
                        alpha=0.92,
                    )
                    ax.vlines(
                        x,
                        [min(v) / scale for v in series],
                        [max(v) / scale for v in series],
                        colors=color,
                        alpha=0.23,
                        lw=1.6,
                    )
            if j == 1:
                ax.set_yscale("log")
            else:
                ax.set_ylim(bottom=0)
            ax.set_ylabel(axis)
            ax.set_title(label, loc="left", weight="bold", fontsize=11)
            ax.set_xticks([0, 1, 2], ["2 inputs", "4 inputs", "8 inputs"])
            ax.grid(axis="y", alpha=0.2)
            if i == 0:
                ax.text(0, 1.23, title, transform=ax.transAxes, fontsize=12, weight="bold")
    fig.suptitle(
        "Scaling receive across inputs that share one producer log",
        x=0.028,
        y=0.976,
        ha="left",
        fontsize=19,
        weight="bold",
    )
    fig.text(
        0.029,
        0.899,
        "Balanced traffic · 64-byte messages · RoundRobin · six paired rounds per cell",
        fontsize=11,
    )
    handles = [Line2D([0], [0], color=c, marker="D", label=n, linewidth=2) for n, c in MODES.values()]
    handles += [
        Line2D([0], [0], color="#65707a", linestyle=line, label=name, linewidth=2)
        for line, name in (("--", "Stock"), ("-", "Cached route filter"))
    ]
    fig.legend(handles=handles, loc="lower left", bbox_to_anchor=(0.026, 0.046), ncol=4, frameon=False)
    fig.text(
        0.029,
        0.027,
        "Points show trial medians. Vertical ranges cover all six trials. Latency starts at each actual offer.",
        fontsize=9.5,
    )
    fig.subplots_adjust(left=0.085, right=0.985, bottom=0.15, top=0.78, wspace=0.38, hspace=0.50)
    fig.savefig(out / "shared-scaling.png", dpi=155)
    plt.close(fig)


def comparisons(data, out):
    fig, axes = plt.subplots(2, 2, figsize=(12.5, 8.0), sharex="col")
    for i, (host, title) in enumerate(HOSTS.items()):
        initial = read(data, host, "formal")
        again = read(data, host, "confirm")
        control = read(data, host, "control")
        for j, (key, xlabel) in enumerate(
            (
                ("completed_per_second", "Completed throughput change (%)"),
                ("worst_delivery_p99_ns", "Worst-input delivery p99 change (%)"),
            )
        ):
            ax = axes[i, j]
            for n, name in enumerate(CASES):
                for m, (_, color) in MODES.items():
                    y = -n + (0.145 if m == "rr-none" else -0.145)
                    values = paired(initial, key, name, m)
                    ax.plot([min(values), max(values)], [y, y], color=color, alpha=0.37, lw=1.2)
                    ax.scatter(values, [y] * len(values), color=color, alpha=0.56, s=17, linewidth=0)
                    ax.scatter(
                        [median(values)],
                        [y],
                        color=color,
                        s=50,
                        marker="D",
                        edgecolors="white",
                        linewidths=0.6,
                        zorder=3,
                    )
                    if any(r["name"] == name for r in again):
                        ax.scatter(
                            [median(paired(again, key, name, m))],
                            [y - 0.10],
                            edgecolors=color,
                            facecolors="white",
                            s=28,
                            marker="s",
                            lw=1.4,
                            zorder=4,
                        )
                    if any(r["name"] == name for r in control):
                        ax.scatter(
                            [median(paired(control, key, name, m))],
                            [y + 0.095],
                            color="#7f8790",
                            s=23,
                            marker="x",
                            linewidths=1.3,
                            zorder=4,
                        )
            ax.set_title(title, loc="left", weight="bold")
            ax.set_yticks([-n for n in range(len(CASES))], list(CASES.values()), fontsize=9)
            ax.set_ylim(-5.55, 0.53)
            ax.grid(axis="x", alpha=0.2)
            ax.axvline(0, color="#78838b", lw=0.9)
            ax.tick_params(axis="x", labelbottom=True)
            ax.set_xlabel(xlabel + (" · higher is better" if j == 0 else " · lower is better"), fontsize=9)
    fig.suptitle(
        "Shared-log gains, skewed traffic, and distinct-log controls",
        x=0.028,
        y=0.974,
        ha="left",
        fontsize=19,
        weight="bold",
    )
    fig.text(0.029, 0.912, "Candidate versus stock · 64-byte messages · saturated offers", fontsize=11)
    fig.text(
        0.029,
        0.036,
        "Dots are individual pairs. Diamonds show the main median, squares the repeat median, and gray × stock against itself.",
        fontsize=9.5,
    )
    fig.subplots_adjust(left=0.166, right=0.985, top=0.843, bottom=0.114, wspace=0.49, hspace=0.54)
    fig.savefig(out / "paired-results.png", dpi=155)
    plt.close(fig)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("data", type=Path)
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    plt.rcParams.update(
        {
            "font.family": "DejaVu Sans",
            "axes.spines.top": False,
            "axes.spines.right": False,
            "axes.spines.left": False,
            "font.size": 10,
        }
    )
    scaling(args.data, args.output)
    comparisons(args.data, args.output)


if __name__ == "__main__":
    main()
