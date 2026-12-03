#!/usr/bin/env python3
"""Replay the Queue backlog sweeps and plot their measured tails."""

import argparse
from pathlib import Path
from statistics import median
from typing import NamedTuple


COLOR = "#15735E"
COMPLETED = "completed_messages_per_second"
OFFERED = "offer_rate"
CREDITS = "credits"
REVISIONS = {
    "baseline": ("Step 7.5", "--", "o", "none", 6.5, 4),
    "candidate": ("Step 7.6", "-", "s", COLOR, 4.5, 3),
}
X_LABELS = {
    COMPLETED: "Verified throughput (k messages/s)",
    OFFERED: "Offered rate (k messages/s)",
    CREDITS: "Queue credit limit (messages)",
}
X_DIVISORS = {COMPLETED: 1000, OFFERED: 1000, CREDITS: 1}


class Panel(NamedTuple):
    x: str
    y: str
    title: str
    unit: str
    divisor: int = 1


def latency_panels(x):
    return (
        Panel(x, "delivery_p99_ns", "Delivery p99", "µs", 1000),
        Panel(x, "accepted_backlog_lower_p99", "Accepted backlog p99 · lower bound", "Messages"),
        Panel(x, "before_receive_p99_ns", "Before receive p99", "µs", 1000),
        Panel(x, "in_receive_p99_ns", "Inside receive p99", "µs", 1000),
    )


RATE_PANELS = (
    Panel(OFFERED, COMPLETED, "Verified completions vs. offered rate", "k messages/s", 1000),
    *latency_panels(COMPLETED),
    Panel(OFFERED, "scheduled_delivery_p99_ns", "Scheduled delivery p99", "µs", 1000),
)
CREDIT_PANELS = (
    Panel(CREDITS, COMPLETED, "Verified throughput", "k messages/s", 1000),
    Panel(CREDITS, "delivery_p99_ns", "Delivery p99", "µs", 1000),
    Panel(CREDITS, "accepted_backlog_lower_p99", "Accepted backlog p99 · lower bound", "Messages"),
)


def groups_for(observations, sweep):
    """Keep fixed-credit rate sweeps and fixed-offer credit sweeps separate."""
    key = CREDITS if sweep == "rate" else OFFERED
    for host, rows in observations:
        groups = {}
        for row in rows:
            request = row["request"]
            if sweep in request["sweeps"] and (sweep != "rate" or request[OFFERED] != 0):
                groups.setdefault(request[key], []).append(row)
        for value, rows in sorted(groups.items()):
            if sweep == "rate":
                label = f"{host} · {value:,} Queue credits"
            elif value == 0:
                label = f"{host} · continuous offer"
            else:
                label = f"{host} · {value:,} messages/s offered"
            yield label, rows


def values_and_ranges(values, divisor):
    scaled = [value / divisor for value in values]
    middle = median(scaled)
    return middle, middle - min(scaled), max(scaled) - middle


def coordinates(rows, panel):
    x_divisor = X_DIVISORS[panel.x]
    if panel.x == COMPLETED:
        x = values_and_ranges([row["metrics"][panel.x] for row in rows], x_divisor)
    else:
        x = (rows[0]["request"][panel.x] / x_divisor, 0, 0)
    y = values_and_ranges([row["metrics"][panel.y] for row in rows], panel.divisor)
    return x, y


def draw_panel(axis, rows, panel, variable):
    from matplotlib.ticker import MaxNLocator, ScalarFormatter

    points = {}
    for row in rows:
        request = row["request"]
        if panel.y in row["metrics"] and row["metrics"][panel.y] is not None:
            points.setdefault((request["revision"], request[variable]), []).append(row)
    if not points:
        raise ValueError(f"No results for {panel.y}")

    if panel.x == OFFERED and panel.y == COMPLETED:
        targets = [value / 1000 for _, value in points]
        bounds = [min(targets), max(targets)]
        axis.plot(bounds, bounds, color="#6B7280", linewidth=1, linestyle=":", label="Offer = completion")
        axis.legend(loc="upper left", frameon=False, fontsize=8.5, handlelength=2)

    lower, upper = [], []
    for revision, (_, line, marker, face, size, level) in REVISIONS.items():
        lane = [coordinates(group, panel) for (rev, _), group in sorted(points.items()) if rev == revision]
        if not lane:
            raise ValueError(f"Missing {revision} measurements for {panel.y}")
        x, y = zip(*lane)
        x_median, x_below, x_above = zip(*x)
        y_median, y_below, y_above = zip(*y)
        lower.extend(value - down for value, down in zip(y_median, y_below))
        upper.extend(value + up for value, up in zip(y_median, y_above))
        axis.errorbar(x_median, y_median, xerr=[x_below, x_above] if panel.x == COMPLETED else None,
                      yerr=[y_below, y_above], color=COLOR, linestyle=line, marker=marker,
                      markerfacecolor=face, markeredgewidth=1.1, markersize=size, linewidth=1.35,
                      elinewidth=1, capsize=2.5, zorder=level)

    title = panel.title
    if panel.y == "scheduled_delivery_p99_ns" and max(upper) >= 500:
        axis.set_yscale("symlog", linthresh=10)
        title += " · log above 10 µs"
    if panel.x == CREDITS:
        levels = sorted({value for _, value in points})
        axis.set_xscale("log", base=2)
        axis.set_xticks(levels)
        axis.xaxis.set_major_formatter(ScalarFormatter())
        axis.minorticks_off()
    axis.set_title(title, fontsize=11, loc="left", pad=7)
    axis.set_xlabel(X_LABELS[panel.x])
    axis.set_ylabel(panel.unit)
    if panel.x == CREDITS and panel.y == COMPLETED:
        bottom, top = min(lower), max(upper)
        padding = max((top - bottom) * 0.15, top * 0.02)
        axis.set_ylim(bottom - padding, top + padding)
    else:
        axis.set_ylim(bottom=0)
    if panel.unit == "Messages":
        axis.yaxis.set_major_locator(MaxNLocator(integer=True, min_n_ticks=2))
        if max(upper) == 0:
            axis.set_ylim(top=1)
    axis.set_axisbelow(True)
    axis.grid(axis="y", alpha=0.20)
    axis.spines[["top", "right"]].set_visible(False)


def render(output, observations, sweep, panels, title):
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D

    groups = list(groups_for(observations, sweep))
    if not groups:
        raise ValueError(f"No verified {sweep} sweep results")
    variable = OFFERED if sweep == "rate" else CREDITS
    rows_per_group = (len(panels) + 2) // 3
    with plt.rc_context({"font.size": 10.5, "axes.labelsize": 9.5, "xtick.labelsize": 9, "ytick.labelsize": 9}):
        figure = plt.figure(figsize=(12.9, len(groups) * rows_per_group * 2.9 + 0.9), layout="constrained")
        for (label, rows), subfigure in zip(groups, figure.subfigures(len(groups), 1, squeeze=False)[:, 0]):
            subfigure.suptitle(label, fontsize=12, fontweight="semibold")
            for axis, panel in zip(subfigure.subplots(rows_per_group, 3).flat, panels):
                draw_panel(axis, rows, panel, variable)
        legend = [Line2D([], [], color=COLOR, label=label, linestyle=line, marker=marker,
                         markerfacecolor=face, markersize=size)
                  for label, line, marker, face, size, _ in REVISIONS.values()]
        figure.legend(handles=legend, loc="outside lower center", ncols=2, frameon=False, fontsize=10.5)
        figure.suptitle(title + "\nAngaria None · Spin · Medians of runs with full run ranges",
                        fontsize=14, fontweight="semibold")
        figure.savefig(output, dpi=160, facecolor="white")
        plt.close(figure)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohorts", type=Path, nargs="+", help="Complete raw benchmark cohorts")
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()

    import backlog_sweep
    import matplotlib

    matplotlib.use("Agg")
    observations = []
    for cohort in args.cohorts:
        manifest, rows = backlog_sweep.verify(cohort)
        observations.append((manifest["host"]["label"], rows))
    args.output_dir.mkdir(parents=True, exist_ok=True)
    render(args.output_dir / "backlog-rate-sweep.png", observations, "rate", RATE_PANELS,
           "Queue backlog and delivery latency by offered rate")
    render(args.output_dir / "backlog-credit-sweep.png", observations, "credit", CREDIT_PANELS,
           "Queue backlog and delivery latency by credit limit")


if __name__ == "__main__":
    main()
