"""Plot the paired changes with Angaria's established acknowledgment colors."""

import argparse
import json
from pathlib import Path
from statistics import median

import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D
from matplotlib.ticker import FixedLocator, PercentFormatter


HOSTS = {"mac": "Mac Studio · macOS ARM64", "neo": "Neo · Linux ARM64"}
MODES = {"rr-none": ("None", "#15735E"), "rr-required": ("Required", "#176DB2")}
CASES = {
    "distinct-1": "1 input",
    "distinct-2-skewed": "2 distinct · 64:1",
    "distinct-8-skewed": "8 distinct · 64:1",
    "distinct-8": "8 distinct · balanced",
    "shared-8-skewed": "8 shared · 64:1",
}


def read(data, host, cohort):
    return json.loads((data / f"{host}-{cohort}.json").read_text())["rows"]


def paired(rows, case, mode, metric):
    arms = {
        (row["round"], row["arm"]): row["metrics"][metric]
        for row in rows if row["name"] == case and row["profile"] == mode
    }
    return [
        (arms[round_id, "stock"], value)
        for (round_id, arm), value in sorted(arms.items()) if arm == "candidate"
    ]


def changes(rows, case, mode, metric):
    return [100 * (candidate / stock - 1) for stock, candidate in paired(rows, case, mode, metric)]


def render(data, output, title, subtitle, columns):
    fig, axes = plt.subplots(2, 2, figsize=(12.6, 7.35))
    for row, (host, host_label) in enumerate(HOSTS.items()):
        formal = read(data, host, "formal")
        control = read(data, host, "control")
        repeat = read(data, "mac-single-repeat", "formal") if host == "mac" else []
        if host == "mac":
            control += read(data, "mac-single-repeat", "control")
        for ax, (metric, label, units) in zip(axes[row], columns):
            for index, case in enumerate(CASES):
                for mode, (_, color) in MODES.items():
                    y = -index + (0.135 if mode == "rr-none" else -0.135)
                    values = changes(formal, case, mode, metric)
                    ax.hlines(y, min(values), max(values), color=color, alpha=0.34, lw=1)
                    ax.scatter(values, [y] * len(values), color=color, alpha=0.50, s=18, linewidth=0)
                    ax.scatter(median(values), y, color=color, s=50, marker="D",
                               edgecolors="white", linewidth=0.7, zorder=3)
                    repeated = changes(repeat, case, mode, metric)
                    if repeated:
                        ax.scatter(median(repeated), y - 0.08, facecolors="white", edgecolors=color,
                                   s=35, marker="s", linewidths=1.1, zorder=4)
                    noise = changes(control, case, mode, metric)
                    if noise:
                        ax.scatter(median(noise), y + 0.065, color="#626e78", s=25, marker="x",
                                   linewidths=1.2, zorder=4)
            ax.set_yticks([-i for i in range(len(CASES))], list(CASES.values()), fontsize=9)
            ax.set_ylim(-4.48, 0.48)
            ax.set_xscale("symlog", linthresh=15)
            lower, upper = ax.get_xlim()
            if upper > 180:
                ticks = (10, 50, 200, 1000)
            elif upper - lower > 60:
                ticks = (10, 25, 50, 100)
            else:
                ticks = (5, 10, 15, 25)
            positions = [*(-t for t in reversed(ticks)), 0, *ticks]
            ax.xaxis.set_major_locator(FixedLocator([x for x in positions if lower <= x <= upper]))
            ax.xaxis.set_major_formatter(PercentFormatter(xmax=100, decimals=0))
            ax.set_xlabel(units + " · candidate versus stock", fontsize=9)
            ax.set_title(f"{host_label} / {label}", loc="left", fontsize=10, weight="bold")
            ax.grid(axis="x", alpha=0.24)
            ax.axvline(0, color="#606d77", lw=0.9)
            ax.tick_params(axis="y", length=0)
    fig.suptitle(title, x=0.03, y=0.977, ha="left", fontsize=18, weight="bold")
    fig.text(0.03, 0.917, subtitle, fontsize=10.5)
    handles = [Line2D([0], [0], color=c, marker="D", lw=0, label=n) for n, c in MODES.values()]
    handles.append(Line2D([0], [0], color="#626e78", marker="s", markerfacecolor="white", lw=0,
                          label="Mac single-input repeat median"))
    handles.append(Line2D([0], [0], color="#626e78", marker="x", lw=0, label="Stock vs stock median"))
    fig.legend(handles=handles, loc="lower left", bbox_to_anchor=(0.025, 0.050), ncol=4, frameon=False)
    fig.text(0.03, 0.034, "Dots show individual pairs. Diamonds show the median paired change."
             " The percentage scale compresses changes beyond ±15%.", fontsize=9)
    fig.subplots_adjust(left=0.153, right=0.982, top=0.85, bottom=0.165, wspace=0.49, hspace=0.54)
    fig.savefig(output, dpi=150)
    plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    plt.rcParams.update({
        "font.family": "DejaVu Sans", "axes.spines.top": False, "axes.spines.right": False,
        "axes.spines.left": False, "font.size": 10,
    })
    render(args.data, args.output / "throughput-latency.png",
           "Can a Source reuse an empty input result?",
           "RoundRobin · 64-byte messages · saturated offers · six matched A/B rounds per cell",
           (
               ("completed_per_second", "Completed throughput", "Change (%), higher is better"),
               ("primary_delivery_p99_ns", "Primary input delivery p99", "Change (%), lower is better"),
           ))
    render(args.data, args.output / "consumer-cpu-tail.png",
           "Consumer cost and worst-input tail latency",
           "The primary input publishes 64 times as many measured messages as each secondary in skewed cases",
           (
               ("consumer_cpu_ns_per_message", "Consumer CPU per completion", "Change (%), lower is better"),
               ("worst_delivery_p99_ns", "Worst input delivery p99", "Change (%), lower is better"),
           ))


if __name__ == "__main__":
    main()
