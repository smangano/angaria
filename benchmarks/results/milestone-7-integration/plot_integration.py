#!/usr/bin/env python3
"""Plot paired integration results after strictly replaying the original attempts."""

import argparse
import json
from pathlib import Path

import credit_wait_study


WORKLOADS = (
    ("stalled-b64", "Stalled receiver · 1 credit · 64 B"),
    ("burst-b256", "Bursts · 4 credits · 256 B"),
    ("long-b64", "Sustained · 64 credits · 64 B"),
    ("high-credit-b1024", "High credit · 512 credits · 1,024 B"),
    ("ordinary-direct", "Ordinary Direct · 64 B"),
    ("ordinary-publishing", "Ordinary Publishing · 64 B"),
)
METRICS = (
    ("completed_messages_per_second", "Completed throughput"),
    ("delivery_p99_ns", "Delivery p99"),
    ("acknowledgment_p99_ns", "Acknowledgment p99"),
)
MODES = (("none", "Angaria None", "#15735E"), ("required", "Angaria Required", "#176DB2"))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohort", type=Path, help="restored Mac native qualification results")
    parser.add_argument("output", type=Path, help="path for the rendered PNG")
    args = parser.parse_args()
    manifest = json.loads((args.cohort / "manifest.json").read_text())
    options = manifest["options"]
    if not options.get("native_qualification") or options["smoke"] or options["eventfd"]:
        parser.error("Use the full Spin-only native qualification cohort")
    if args.output.suffix.lower() != ".png":
        parser.error("Supply a .png output path")
    host, summary = credit_wait_study.verify(args.cohort)
    baseline, candidate = (manifest["builds"][revision]["version"] for revision in ("baseline", "candidate"))

    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.ticker import FuncFormatter, MaxNLocator

    labels = []
    headings = []
    rows = []
    for case, label in WORKLOADS:
        headings.append(len(labels))
        labels.append(label)
        kind = manifest["cases"][case]["kind"]
        method = "native" if kind == "credit" else "immediate"
        profile = "native" if kind == "publishing" else "rr"
        for mode, name, color in MODES:
            lane = summary[case][f"candidate spin {method} {profile}-{mode}"]
            rows.append((len(labels), color, lane["comparison"]["paired_change_percent"]))
            labels.append(name)

    fig, axes = plt.subplots(1, len(METRICS), figsize=(12.2, 7.7), sharey=True)
    fig.subplots_adjust(left=0.254, right=0.97, bottom=0.117, top=0.831, wspace=0.24)
    fig.text(0.045, 0.951, "Milestone 7 integration performance", color="#183149", fontsize=20, fontweight="bold")
    fig.text(0.045, 0.911, f"{host}  ·  Spin  ·  {baseline} → {candidate}  ·  {options['rounds']} paired rounds",
             color="#405366", fontsize=11)
    fig.text(0.045, 0.036, "Points show the median paired change. Whiskers show the full range. "
             "Acknowledgment applies to Required.", color="#405366", fontsize=9)

    for ax, (field, title) in zip(axes, METRICS):
        for y in headings:
            ax.axhspan(y - 0.46, y + 0.46, color="#edf1f5", lw=0, zorder=0)
        ax.axvline(0, color="#405366", linestyle="--", linewidth=1, zorder=2)
        for y, color, metrics in rows:
            if field not in metrics:
                continue
            spread = metrics[field]
            low, median, high = (spread[stat] for stat in ("min", "median", "max"))
            ax.errorbar(median, y, xerr=[[median - low], [high - median]], fmt="o", color=color,
                        markersize=5, capsize=2.5, elinewidth=1.2, zorder=3)
        ax.set_title(title, fontsize=11, loc="left", pad=10, fontweight="bold")
        ax.set_xlabel(f"Change vs {baseline}", fontsize=10)
        ax.tick_params(axis="both", length=0, labelsize=9, pad=5)
        ax.xaxis.set_major_locator(MaxNLocator(nbins=5))
        ax.xaxis.set_major_formatter(FuncFormatter(lambda x, _: f"{x:+g}%" if x else "0%"))
        ax.grid(axis="x", color="#dce3e9", linewidth=0.8)
        ax.spines[["top", "right", "left"]].set_visible(False)
        ax.spines["bottom"].set_color("#b3c2cf")
    axes[0].set_ylim(len(labels) - 0.5, -0.5)
    axes[0].set_yticks(range(len(labels)), labels)
    colors = {row[0]: row[1] for row in rows}
    for y, tick in enumerate(axes[0].get_yticklabels()):
        tick.set_color(colors.get(y, "#23374b"))
        tick.set_fontweight("bold" if y in headings else "normal")

    args.output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.output, dpi=160)
    plt.close(fig)


if __name__ == "__main__":
    main()
