#!/usr/bin/env python3
"""Render the matched Neo historical summary and tail attribution to SVG."""

import argparse
from html import escape
import json
from pathlib import Path
from statistics import median


INK = "#172D3C"
MUTED = "#455D6B"
GRID = "#D9E3E9"
NONE = "#15735E"
REQUIRED = "#176DB2"
CASES = (
    ("credit-64", "Unpaced"),
    ("paced-500k-credit-64", "Paced at 500k msg/s"),
)
PROFILES = (
    ("public-send-recorded", "None", NONE),
    ("public-send-acknowledged", "Required", REQUIRED),
)


class Plot:
    def __init__(self, width, height, title, description):
        self.elements = [
            f'<svg xmlns="http://www.w3.org/2000/svg" width="{width}" height="{height}" '
            f'viewBox="0 0 {width} {height}" role="img" aria-labelledby="title description">',
            f'<title id="title">{escape(title)}</title>',
            f'<desc id="description">{escape(description)}</desc>',
        ]

    def rect(self, x, y, width, height, fill, stroke="none", radius=0):
        self.elements.append(
            f'<rect x="{x:g}" y="{y:g}" width="{width:g}" height="{height:g}" '
            f'rx="{radius:g}" fill="{fill}" stroke="{stroke}"/>'
        )

    def line(self, x1, y1, x2, y2, color, width=1, opacity=1):
        self.elements.append(
            f'<line x1="{x1:g}" y1="{y1:g}" x2="{x2:g}" y2="{y2:g}" '
            f'stroke="{color}" stroke-width="{width:g}" opacity="{opacity:g}" stroke-linecap="round"/>'
        )

    def circle(self, x, y, radius, stroke):
        self.elements.append(
            f'<circle cx="{x:g}" cy="{y:g}" r="{radius:g}" fill="white" '
            f'stroke="{stroke}" stroke-width="1.6"/>'
        )

    def text(self, x, y, content, size=14, color=INK, weight=400, anchor="start"):
        self.elements.append(
            f'<text x="{x:g}" y="{y:g}" fill="{color}" font-size="{size:g}" '
            f'font-weight="{weight}" text-anchor="{anchor}" '
            'font-family="system-ui, -apple-system, sans-serif" '
            f'font-variant-numeric="tabular-nums">{escape(content)}</text>'
        )

    def save(self, output):
        output.write_text("\n".join([*self.elements, "</svg>", ""]), encoding="utf-8")


def plot_metric(plot, paired, x, title, metric, maximum, divisions):
    y = 151
    plot.rect(x, y, 527, 346, "white", GRID, radius=12)
    plot.text(x + 20, y + 36, title, size=20, weight=700)
    inner_left = x + 111
    inner_right = x + 375

    def position(value):
        return inner_left + value * (inner_right - inner_left) / maximum

    plot.text(x + 505, y + 73, "0.6.8 → 0.9.7", size=13, color=MUTED, weight=600, anchor="end")
    for tick in divisions:
        p = position(tick)
        plot.line(p, y + 82, p, y + 294, GRID)
        plot.text(p, y + 320, str(tick), size=12, color=MUTED, anchor="middle")

    for case_position, (case, case_label) in enumerate(CASES):
        group_y = y + 103 + 111 * case_position
        plot.text(x + 20, group_y, case_label, size=13, color=MUTED, weight=650)
        for row_position, (profile, profile_label, color) in enumerate(PROFILES):
            row_y = group_y + 25 + row_position * 34
            pairs = paired[(case, profile, metric)]["pairs"]
            values = {version: [pair[version] / 1000 for pair in pairs] for version in ("base", "head")}
            medians = [median(values[version]) for version in ("base", "head")]
            plot.text(x + 20, row_y + 5, profile_label, size=14, color=color, weight=700)
            plot.line(position(medians[0]), row_y - 5, position(medians[1]), row_y + 5, color, opacity=0.46)
            for version, offset in (("base", -5), ("head", 5)):
                points = values[version]
                minimum, maximum_run = position(min(points)), position(max(points))
                plot.line(minimum, row_y + offset, maximum_run, row_y + offset, color, 2, 0.50)
                for limit in (minimum, maximum_run):
                    plot.line(limit, row_y + offset - 2, limit, row_y + offset + 2, color, 1, 0.52)
            plot.circle(position(medians[0]), row_y - 5, 4, color)
            plot.rect(position(medians[1]) - 4, row_y + 1, 8, 8, color, radius=1)
            plot.text(x + 505, row_y + 5, f"{medians[0]:.1f} → {medians[1]:.1f}",
                      size=14, color=INK, weight=600, anchor="end")


def plot_tail(plot, comparison, case, label, x):
    y = 580
    plot.rect(x, y, 527, 218, "white", GRID, radius=12)
    plot.text(x + 20, y + 32, label, size=17, weight=700)
    plot.text(x + 407, y + 32, "0.6.8", size=13, color=MUTED, weight=600, anchor="end")
    plot.text(x + 505, y + 32, "0.9.7", size=13, color=MUTED, weight=600, anchor="end")
    metrics = comparison[(case, "public-send-recorded")]["metrics"]
    stages = (
        ("Offer to send return (µs)", "delivery_tail_offer_to_send_return_ns_p50", 1000, False),
        ("Send return to delivery (µs)", "delivery_tail_send_return_to_delivery_ns_p50", 1000, True),
        ("Delivery to verification (µs)", "delivery_tail_delivery_to_verified_ns_p50", 1000, False),
        ("Later sends returned before delivery (messages)", "delivery_tail_later_sends_returned_count_p50", 1, False),
    )
    for index, (stage, metric, divisor, emphasis) in enumerate(stages):
        row_y = y + 67 + 39 * index
        color = NONE if emphasis else INK
        weight = 700 if emphasis else 400
        if emphasis:
            plot.rect(x + 10, row_y - 25, 507, 36, "#EBF6F1", radius=5)
        plot.text(x + 20, row_y, stage, size=14, color=color, weight=weight)
        for revision, right in (("base", 407), ("head", 505)):
            value = metrics[metric][f"{revision}_median"] / divisor
            precision = 1 if divisor == 1 else 2
            plot.text(x + right, row_y, f"{value:.{precision}f}", size=15, color=color,
                      weight=weight, anchor="end")


def render(summary, history, output):
    cohort, = history["cohorts"]
    if summary["suite"] != cohort["suite"]:
        raise ValueError("Historical summary and tail evidence describe different cohorts")
    if (cohort["host"], cohort["revisions"]["base"]["version"], cohort["revisions"]["head"]["version"]) != (
        "Neo", "0.6.8", "0.9.7"
    ):
        raise ValueError("Expected the Neo 0.6.8 and 0.9.7 comparisons")
    expected_pairs = 6
    paired = {(row["case"], row["profile"], row["metric"]): row for row in summary["paired"]}
    comparison = {(row["case"], row["profile"]): row for row in cohort["comparisons"]}
    for case, _ in CASES:
        for profile, _, _ in PROFILES:
            for metric in ("completed_rate", "delivery_p99"):
                if len(paired[(case, profile, metric)]["pairs"]) != expected_pairs:
                    raise ValueError(f"Expected six paired rounds for {case} / {profile} / {metric}")

    plot = Plot(1120, 883, "Neo recorded transport, Angaria 0.6.8 and 0.9.7",
                "Matched completed throughput, offer-to-delivery p99, and where the slowest recorded None deliveries spend time.")
    plot.rect(0, 0, 1120, 883, "#F4F7F9")
    plot.text(24, 49, "Neo recorded transport from 0.6.8 to 0.9.7", size=32, weight=750)
    plot.text(24, 80, "64-byte messages · 64 Queue credits · 8,192 prior messages · six matched rounds per workload",
              size=16, color=MUTED)

    plot.circle(29, 115, 4, MUTED)
    plot.text(43, 120, "0.6.8", size=14, color=MUTED)
    plot.rect(107, 111, 8, 8, MUTED, radius=1)
    plot.text(122, 120, "0.9.7", size=14, color=MUTED)
    plot.text(215, 120, "Angaria None", size=14, color=NONE, weight=700)
    plot.text(364, 120, "Angaria Required", size=14, color=REQUIRED, weight=700)
    plot.text(570, 120, "Markers are medians. Whiskers show the six-run minimum and maximum.", color=MUTED)

    plot_metric(plot, paired, 24, "Completed throughput (k msg/s)", "completed_rate", 800, range(0, 801, 200))
    plot_metric(plot, paired, 569, "Offer-to-delivery p99 (µs)", "delivery_p99", 240, range(0, 241, 60))

    plot.text(24, 538, "Where the slowest Angaria None deliveries spent time", size=22, weight=750)
    plot.text(24, 563, "For each round, take the median among messages at or above that round’s delivery p99, then take the median across rounds.",
              size=14, color=MUTED)
    for x, (case, label) in zip((24, 569), CASES):
        plot_tail(plot, comparison, case, label, x)

    plot.text(24, 827, "Send return to delivery includes any Queue waiting, scheduling, and receive API work.",
              size=14, color=MUTED)
    plot.text(24, 852, "In the paced case, throughput is measured over the completion window. The offered schedule targets 500k msg/s.",
              size=14, color=MUTED)
    plot.save(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summary", type=Path)
    parser.add_argument("history_tails", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    render(json.loads(args.summary.read_text(encoding="utf-8")),
           json.loads(args.history_tails.read_text(encoding="utf-8")), args.output)


if __name__ == "__main__":
    main()
