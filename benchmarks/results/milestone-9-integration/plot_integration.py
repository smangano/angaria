#!/usr/bin/env python3
"""Render paired Milestone 9 integration changes from ordinary.py summaries."""

import argparse
from dataclasses import dataclass
from html import escape
import json
from math import ceil, floor, isfinite
from pathlib import Path
from statistics import median


PROFILES = (
    ("public-send-recorded", "Angaria None", "#15735E"),
    ("public-send-acknowledged", "Angaria Required", "#176DB2"),
    ("nanomsg", "nanomsg", "#B3550A"),
)
METRICS = (
    ("completed_rate", "Completed throughput", "Higher is better →", 5),
    ("delivery_p99", "Delivery p99", "← Lower is better", 10),
)
INK = "#192D39"
MUTED = "#506773"
GRID = "#DBE5EA"


@dataclass(frozen=True)
class Change:
    low: float
    center: float
    high: float
    pairs: int


def read_changes(path):
    summary = json.loads(path.read_text(encoding="utf-8"))
    changes = {}
    for profile, *_ in PROFILES:
        for metric, *_ in METRICS:
            rows = [row for row in summary["paired"]
                    if (row["case"], row["profile"], row["metric"]) == ("credit-64", profile, metric)]
            if len(rows) != 1:
                raise ValueError(f"{path}: expected one credit-64 row for {profile}/{metric}")
            pairs = rows[0]["pairs"]
            if not pairs:
                raise ValueError(f"{path}: missing pairs for {profile}/{metric}")
            ratios = [pair["head_over_base"] for pair in pairs]
            if any(not isfinite(ratio) or ratio <= 0 for ratio in ratios):
                raise ValueError(f"{path}: invalid paired ratio for {profile}/{metric}")
            percents = [100 * (ratio - 1) for ratio in ratios]
            changes[(profile, metric)] = Change(min(percents), median(percents), max(percents), len(pairs))
    return changes


def axis_ticks(changes, step):
    low = min(-step, *(change.low for change in changes))
    high = max(step, *(change.high for change in changes))
    while ceil(high / step) - floor(low / step) > 8:
        step *= 2
    return range(floor(low / step) * step, ceil(high / step) * step + 1, step)


def label(x, y, value, *, size=13, color=INK, weight=400, anchor="start"):
    return (f'<text x="{x:.2f}" y="{y:.2f}" font-size="{size}" fill="{color}" '
            f'font-weight="{weight}" text-anchor="{anchor}">{escape(value)}</text>')


def line(x1, y1, x2, y2, color, *, width=1, opacity=1):
    return (f'<line x1="{x1:.2f}" y1="{y1:.2f}" x2="{x2:.2f}" y2="{y2:.2f}" '
            f'stroke="{color}" stroke-width="{width}" stroke-opacity="{opacity}"/>')


def panel(x, metric, title, direction, step, hosts):
    ticks = axis_ticks([changes[(profile, metric)] for _, changes in hosts
                        for profile, *_ in PROFILES], step)

    def position(value):
        return x + 149 + 321 * (value - ticks[0]) / (ticks[-1] - ticks[0])

    yield f'<rect x="{x}" y="116" width="565" height="357" rx="13" fill="white" stroke="{GRID}"/>'
    yield label(x + 18, 153, title, size=22, weight=700)
    yield label(x + 547, 180, "Median change", color=MUTED, weight=600, anchor="end")
    for tick in ticks:
        px = position(tick)
        yield line(px, 190, px, 411, GRID if tick else "#7B929F", width=1 if tick else 2)
        yield label(px, 430, f"{tick:g}%", size=11, color=MUTED, anchor="middle")
    yield label(x + 547, 453, direction, color=MUTED, weight=600, anchor="end")

    for group, (host, changes) in enumerate(hosts):
        top = 208 + 106 * group
        pair_counts = {changes[(profile, metric)].pairs for profile, *_ in PROFILES}
        if len(pair_counts) != 1:
            raise ValueError(f"{host}: pair count differs between profiles for {metric}")
        pairs, = pair_counts
        yield label(x + 18, top, f"{host} · {pairs} pairs", color=MUTED, weight=700)
        for offset, (profile, name, color) in enumerate(PROFILES):
            y = top + 22 + offset * 23
            change = changes[(profile, metric)]
            left, center, right = map(position, (change.low, change.center, change.high))
            yield (f"<g><title>{escape(host)} {escape(name)}. Median {change.center:+.2f}%, "
                   f"range {change.low:+.2f}% to {change.high:+.2f}%.</title>")
            yield label(x + 18, y + 4, name, color=color, weight=600)
            yield line(left, y, right, y, color, width=2, opacity=0.65)
            yield line(left, y - 4, left, y + 4, color, opacity=0.8)
            yield line(right, y - 4, right, y + 4, color, opacity=0.8)
            yield f'<circle cx="{center:.2f}" cy="{y}" r="4.5" fill="{color}"/>'
            yield label(x + 547, y + 4, f"{change.center:+.2f}%", size=14, color=color,
                        weight=700, anchor="end")
            yield "</g>"


def render(mac, neo, output):
    hosts = (("Mac Studio", mac), ("Neo", neo))
    parts = [
        '<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="521" viewBox="0 0 1200 521" '
        'role="img" aria-labelledby="title description" font-family="system-ui, sans-serif">',
        '<title id="title">Milestone 9 paired integration benchmarks</title>',
        '<desc id="description">Percent changes from 0.9.8 to 0.9.9 in completed throughput '
        'and delivery p99 for Angaria None, Angaria Required, and nanomsg on Mac Studio and Neo. '
        'Dots are paired medians and whiskers span the observed paired changes.</desc>',
        '<rect width="1200" height="521" fill="#F4F7F9"/>',
        label(24, 49, "Milestone 9 paired integration benchmarks", size=32, weight=750),
        label(24, 82, "0.9.8 → 0.9.9 · 64-byte messages · 64 Queue credits", size=16, color=MUTED),
    ]
    for index, (metric, title, direction, step) in enumerate(METRICS):
        parts.extend(panel(24 + 587 * index, metric, title, direction, step, hosts))
    parts.append(label(24, 501, "Dots show the median of paired changes. Whiskers show the observed range.",
                       size=14, color=MUTED))
    parts.append("</svg>")
    output.write_text("\n".join(parts) + "\n", encoding="utf-8")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("mac_summary", type=Path)
    parser.add_argument("neo_summary", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    render(read_changes(args.mac_summary), read_changes(args.neo_summary), args.output)


if __name__ == "__main__":
    main()
