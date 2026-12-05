#!/usr/bin/env python3
"""Plot order-path changes after strictly replaying the paired raw attempts."""

import argparse
from pathlib import Path

import producer_isolation_study


REQUIRED_BLUE = "#176DB2"
METRICS = (
    ("throughput_orders_per_second", "Completed orders/s"),
    ("delivery_p99_ns", "End-to-end delivery p99"),
    ("acknowledgment_p99_ns", "End-to-end acknowledgment p99"),
    ("maximum_acknowledgment_gap_ns", "Maximum gap between ACKs"),
)
PHASES = (
    ("records", "Telemetry record budget", (("burst", "Live burst"), ("exhausted", "Log full"))),
    ("bytes", "Telemetry byte budget", (("burst", "Live burst"), ("exhausted", "Log full"))),
    ("stall-replace", "Telemetry consumer", (("stalled", "Peer stalled"), ("absent", "Peer absent"),
                                            ("replacement", "Peer replaced"))),
)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohorts", nargs="+", type=Path, help="one restored cohort per host")
    parser.add_argument("--output", required=True, type=Path, help="path for the rendered PNG")
    args = parser.parse_args()
    if args.output.suffix.lower() != ".png":
        parser.error("Supply a .png output path")

    cohorts = []
    for path in args.cohorts:
        manifest, reports = producer_isolation_study.verify(path.resolve())
        cohorts.append((manifest, producer_isolation_study.summarize(reports, manifest["options"])["profiles"]))
    if len({manifest["host"]["label"] for manifest, _ in cohorts}) != len(cohorts):
        parser.error("Supply one cohort per distinct host label")
    if len({manifest["build"]["commit"] for manifest, _ in cohorts}) != 1:
        parser.error("Use cohorts measured at the same revision")

    import matplotlib

    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.ticker import FixedLocator, FuncFormatter, MaxNLocator

    height = 1.65 + 3.65 * len(cohorts)
    fig, axes = plt.subplots(len(cohorts), len(METRICS), figsize=(13.3, height), squeeze=False,
                             sharex="col", sharey="row")
    fig.subplots_adjust(left=0.192, right=0.974, bottom=0.78 / height, top=1 - 1.36 / height,
                        wspace=0.27, hspace=0.40)
    build = cohorts[0][0]["build"]
    fig.text(0.043, 1 - 0.35 / height, "Order path under telemetry pressure", color="#183149",
             fontsize=20, fontweight="bold")
    fig.text(0.043, 1 - 0.63 / height, f"Step 8.1  ·  Angaria Required  ·  {build['version']}  ·  {build['commit'][:9]}",
             color="#405366", fontsize=11)
    fig.text(0.043, 0.19 / height, "Points show the median change from the matched control. "
             "Whiskers span the minimum and maximum. The dashed line marks zero change.", color="#405366", fontsize=9)

    extremes = [0.0] * len(METRICS)
    for (manifest, profiles), row_axes in zip(cohorts, axes):
        labels, headings, measurements = [], [], []
        for profile, heading, phases in PHASES:
            if profile not in profiles:
                continue
            headings.append(len(labels))
            labels.append(heading)
            for phase, label in phases:
                measurements.append((len(labels), profiles[profile][phase]))
                labels.append(label)
        options = manifest["options"]
        top = row_axes[0].get_position().y1
        fig.text(0.043, top + 0.28 / height,
                 f"{manifest['host']['label']}  ·  {options['repetitions']} paired rounds  ·  "
                 f"{options['messages']:,} orders per phase", color="#23374b", fontsize=11, fontweight="bold")

        for column, (ax, (field, title)) in enumerate(zip(row_axes, METRICS)):
            for y in headings:
                ax.axhspan(y - 0.45, y + 0.45, color="#edf1f5", lw=0, zorder=0)
            ax.axvline(0, color="#405366", linestyle="--", linewidth=1, zorder=2)
            for y, metrics in measurements:
                spread = metrics[field]["paired_percent"]
                if spread is None:
                    ax.text(0.02, y, "Undefined", transform=ax.get_yaxis_transform(), va="center", fontsize=8)
                    continue
                low, median, high = (spread[stat] for stat in ("minimum", "median", "maximum"))
                extremes[column] = max(extremes[column], abs(low), abs(high))
                ax.errorbar(median, y, xerr=[[median - low], [high - median]], fmt="o", color=REQUIRED_BLUE,
                            markersize=5.8, capsize=2.5, elinewidth=1.2, zorder=3)
            ax.set_title(title, fontsize=10, loc="left", fontweight="bold", pad=8)
            ax.tick_params(axis="both", length=0, labelsize=9, pad=5)
            ax.grid(axis="x", color="#dce3e9", linewidth=0.8)
            ax.spines[["top", "right", "left"]].set_visible(False)
            ax.spines["bottom"].set_color("#b3c2cf")
        row_axes[0].set_ylim(len(labels) - 0.5, -0.5)
        row_axes[0].set_yticks(range(len(labels)), labels)
        for y, tick in enumerate(row_axes[0].get_yticklabels()):
            tick.set_color("#23374b")
            tick.set_fontweight("bold" if y in headings else "normal")

    for ax, extreme in zip(axes[-1], extremes):
        if extreme > 200:
            ax.set_xscale("symlog", linthresh=10)
            ticks = ax.get_xticks()
            positive_ticks = [tick for tick in ticks if tick > 10]
            ax.xaxis.set_major_locator(FixedLocator([tick for tick in ticks if tick < -10 or tick == 0]
                                                     + positive_ticks[-1:]))
            ax.tick_params(axis="x", labelsize=8)
            ax.set_xlabel("Pressure vs control (%)\nLog scale outside ±10%", fontsize=9)
        else:
            ax.xaxis.set_major_locator(MaxNLocator(nbins=5))
            ax.set_xlabel("Pressure vs control (%)", fontsize=9)
        ax.xaxis.set_major_formatter(FuncFormatter(lambda x, _: f"{x:+g}%" if x else "0%"))

    args.output.parent.mkdir(parents=True, exist_ok=True)
    fig.savefig(args.output, dpi=160)
    plt.close(fig)


if __name__ == "__main__":
    main()
