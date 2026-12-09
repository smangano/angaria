"""Render paired changes from the strictly replayed hosted-runner summaries."""
import argparse
import json
from pathlib import Path

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D


HOSTS = {"linux-x86-64": ("Linux x86-64", "o"), "linux-arm64": ("Linux ARM64", "s"),
         "macos-arm64": ("macOS ARM64", "^")}
COLORS = {"None": "#15735E", "Required": "#176DB2"}
CASES = {"main-d1-p64": "1 destination", "main-d2-p64": "2 destinations",
         "main-d4-p64": "4 destinations", "main-d8-p64": "8 destinations",
         "depth1": "1 slot, unpaced", "depth64": "64 slots, unpaced",
         "paced100k": "64 slots, 100k/s"}
TITLES = {"fanout-validation": "Publishing fan-out validation",
          "ephemeral-queue-full": "Ephemeral QueueFull return",
          "producer-credit": "Recorded direct producer credit"}


def reading(directory):
    runs = {}
    for code in HOSTS:
        path = directory / f"{code}.json"
        if path.is_file():
            runs[code] = json.loads(path.read_text())
    return runs


def render(study, summaries, output):
    hosts = reading(summaries)
    if not hosts:
        raise ValueError("No verified summary found")
    cells = [(row["case"], row["profile"]) for row in next(iter(hosts.values()))]
    labels = [CASES[case] + (", Required" if profile.endswith("required") else ", None") for case, profile in cells]
    metrics = [
        ("verified_per_second", "Completed throughput", "Higher is better"),
        ("delivery_p99_ns", "Delivery p99 latency", "Lower is better"),
        ("producer_cpu_ns_per_publication", "Producer CPU per publication", "Lower is better"),
    ]
    if study == "fanout-validation":
        metrics[-1] = ("producer_send_p50_ns", "Producer send p50 latency", "Lower is better")
    height = 3.1 + 0.48 * len(cells)
    figure, axes = plt.subplots(1, len(metrics), figsize=(13.4, height), sharey=True)
    figure.patch.set_facecolor("#ffffff")
    for metric, axis in zip(metrics, axes):
        field, title, direction = metric
        axis.set_title(title, loc="left", fontsize=12, fontweight="bold", pad=8)
        axis.axvline(0, color="#475569", linewidth=1)
        axis.grid(axis="x", color="#e2e8f0")
        offsets = (-0.19, 0, 0.19)
        for (host, rows), offset in zip(hosts.items(), offsets):
            color_marker = HOSTS[host][1]
            keyed = {(row["case"], row["profile"]): row["metrics"][field] for row in rows}
            for row_index, (case, profile) in enumerate(cells):
                data = keyed[(case, profile)]
                if "paired_change_pct" not in data:
                    continue
                center = data["paired_change_pct"]
                noise = data["control_abs_change_pct"]
                color = COLORS["Required" if profile.endswith("required") else "None"]
                axis.hlines(row_index + offset, -noise, noise, linewidth=2, color="#cbd5e1", zorder=2)
                axis.scatter(center, row_index + offset, marker=color_marker, s=44, color=color,
                             edgecolors="white", linewidths=0.55, zorder=3)
        axis.set_ylim(len(cells) - 0.45, -0.55)
        units = "Paired change (%)"
        if max(abs(axis.dataLim.xmin), abs(axis.dataLim.xmax)) > 1500:
            axis.set_xscale("symlog", linthresh=25)
            lower, upper = axis.get_xlim()
            ticks = (-10000, -1000, -100, -25, 0, 25, 100, 1000, 10000)
            visible = [tick for tick in ticks if lower <= tick <= upper]
            axis.set_xticks(visible, [f"{tick:g}" for tick in visible])
            units += ", log scale beyond ±25%"
        axis.set_xlabel(f"{units}\n{direction}", fontsize=9)
        axis.spines[["top", "right", "left"]].set_visible(False)
        axis.tick_params(axis="y", length=0)
    axes[0].set_yticks(range(len(cells)), labels, fontsize=9)
    figure.text(0.04, 1 - 0.17 / height, TITLES[study], va="top", fontweight="bold", fontsize=17)
    figure.text(0.04, 1 - 0.48 / height, "Candidate versus stock Milestone 10 on GitHub-hosted runners",
                va="top", fontsize=10, color="#475569")
    markers = [Line2D([], [], marker=marker, linestyle="none", markersize=7, color="#334155", label=label)
               for code, (label, marker) in HOSTS.items() if code in hosts]
    markers.append(Line2D([], [], color="#cbd5e1", linewidth=3, label="Typical absolute same-binary change"))
    figure.legend(handles=markers, loc="lower center", bbox_to_anchor=(0.5, 0.012), ncol=len(markers),
                  frameon=False, fontsize=9)
    figure.subplots_adjust(left=0.195, right=0.975, top=1 - 0.97 / height, bottom=max(0.19, 0.85 / height), wspace=0.24)
    figure.savefig(output, dpi=155, bbox_inches="tight", pad_inches=0.18)
    plt.close(figure)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", choices=TITLES)
    parser.add_argument("summaries", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    render(args.study, args.summaries, args.output)
