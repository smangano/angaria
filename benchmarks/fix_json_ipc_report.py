#!/usr/bin/env python3
"""Render a paired FIX and JSON delivery comparison from verified summaries."""

import argparse
from html import escape
import json
from math import ceil, floor, isfinite, log10
from pathlib import Path
from statistics import median


FORMATS = (("fix", "FIX TagValue"), ("json", "JSON"))
PROFILES = (
    ("nanomsg", "nanomsg", "#B3550A"),
    ("recover-none", "Angaria None", "#15735E"),
    ("recover-required", "Angaria Required", "#176DB2"),
)
SIZES = (72, 256, 512, 1024)
THROUGHPUT = "completed_messages_per_second"
DELIVERY = "delivery_p99_ns"
ACK = "completion_p99_ns"
METRICS = ((THROUGHPUT, "Completed throughput (k msg/s)"), (DELIVERY, "Delivery p99 (µs)"))
INK = "#182D39"
MUTED = "#516570"
GRID = "#DCE6EB"


def require(condition, message):
    if not condition:
        raise ValueError(message)


def positive(value):
    return type(value) in (float, int) and isfinite(value) and value > 0


def load(path):
    summary = json.loads(path.read_text(encoding="utf-8"))
    require(tuple(summary["sizes"]) == SIZES, f"{path}: unexpected payload sizes")
    rounds = summary["rounds"]
    require(type(rounds) is int and rounds > 0, f"{path}: invalid round count")
    expected = {(format_, size, profile) for format_, _ in FORMATS for size in SIZES for profile, *_ in PROFILES}
    cells = {}
    for cell in summary["cells"]:
        key = cell["format"], cell["payload_bytes"], cell["profile"]
        require(key in expected and key not in cells, f"{path}: unexpected or duplicate cell {key}")
        metrics = cell["run_metrics"]
        by_round = {run["round"]: run for run in metrics}
        require(len(metrics) == rounds and set(by_round) == set(range(1, rounds + 1)),
                f"{path}: incomplete or duplicate rounds for {key}")
        for run in metrics:
            require(positive(run[THROUGHPUT]) and positive(run[DELIVERY]), f"{path}: invalid delivery metrics for {key}")
            ack = run.get(ACK)
            require(positive(ack) if cell["profile"] == "recover-required" else ack is None,
                    f"{path}: incorrect acknowledgment metrics for {key}")
        cells[key] = by_round
    require(set(cells) == expected and summary["attempts"] == rounds * len(cells), f"{path}: incomplete trial matrix")
    return summary, cells


def ranges(cells, key, metric):
    values = [run[metric] / 1000 for run in cells[key].values()]
    return min(values), median(values), max(values)


def ratio(cells, key, metric):
    format_, size, _ = key
    baseline = cells[format_, size, "nanomsg"]
    return median(run[metric] / baseline[round_][metric] for round_, run in cells[key].items())


def number(value):
    return f"{value:,.2f}"


def markdown(value):
    return str(value).replace("|", r"\|").replace("\n", " ")


def table(cells, format_):
    yield "| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |"
    yield "| ---: | --- | ---: | ---: | ---: | ---: | ---: |"
    for size in SIZES:
        for profile, label, _ in PROFILES:
            key = format_, size, profile
            rate = ranges(cells, key, THROUGHPUT)[1]
            delay = ranges(cells, key, DELIVERY)[1]
            rel = [f"{ratio(cells, key, metric):.2f}×" if profile != "nanomsg" else "—" for metric, _ in METRICS]
            acknowledgment = number(ranges(cells, key, ACK)[1]) if profile == "recover-required" else "—"
            yield f"| {size:,} | {label} | {number(rate)} | {rel[0]} | {number(delay)} | {rel[1]} | {acknowledgment} |"


def host_lines(summary):
    host = summary["host"]
    model = markdown(host["cpu_model"])
    vendor = markdown(host["vendor"])
    arch = markdown(host["arch"])
    platform = markdown(host["platform"])
    cpus = host["role_cpus"]
    placement = f" Producer CPU {cpus[0]} and consumer CPU {cpus[1]}." if cpus else " Native scheduler."
    yield f"{model} ({vendor}, {arch}). {platform}.{placement}"
    yield ""
    yield f"Angaria `{summary['version']}` at `{summary['commit']}`. {summary['attempts']:,} verified attempts across {summary['rounds']} rounds."


def consistency(runs):
    yield "## Direction across independent runs"
    yield ""
    yield "Each count covers the eight format and size combinations. A direction counts only when each runner’s within-round median ratio is on the same side of 1. Runs remain independent."
    yield ""
    yield "| Transport | Higher throughput on every runner | Lower throughput on every runner | Lower delivery p99 on every runner | Higher delivery p99 on every runner |"
    yield "| --- | ---: | ---: | ---: | ---: |"
    for profile, label, _ in PROFILES[1:]:
        keys = [(format_, size, profile) for format_, _ in FORMATS for size in SIZES]
        values = [[tuple(ratio(cells, key, metric) for _, cells in runs) for key in keys] for metric, _ in METRICS]
        rate_higher = sum(min(row) > 1 for row in values[0])
        rate_lower = sum(max(row) < 1 for row in values[0])
        latency_lower = sum(max(row) < 1 for row in values[1])
        latency_higher = sum(min(row) > 1 for row in values[1])
        yield f"| {label} | {rate_higher}/8 | {rate_lower}/8 | {latency_lower}/8 | {latency_higher}/8 |"


def report(runs):
    yield "# FIX and JSON IPC by payload size"
    yield ""
    yield "Each trial sends pre-encoded payloads from one process to another and verifies delivery. Angaria uses FIX TagValue for FIX and bounded `OpaqueBytes` for JSON. Both transports carry identical bytes for each format and size. The 72-byte small message accommodates the complete FIX envelope. Encoding and parsing take place outside the transport timing."
    yield ""
    yield "Angaria None records messages with processing acknowledgment disabled. Angaria Required records messages and confirms processing before the receive loop advances. nanomsg uses IPC without recording or processing acknowledgment. The unpaced producer drives each transport to saturation. Tail latency includes time waiting in the transport’s queue under that load."
    yield ""
    yield "Completed throughput counts verified deliveries. Delivery p99 starts with the logical send and ends at the successful receive return. Ack p99 extends to processing acknowledgment in the Required mode. Each absolute value is a median across attempts. Each × nanomsg column is a median of the corresponding within-round ratios. A throughput ratio above 1 favors Angaria. A delivery p99 ratio below 1 favors Angaria."
    if len(runs) > 1:
        yield ""
        yield from consistency(runs)
    for index, (summary, cells) in enumerate(runs, 1):
        yield ""
        yield f"## {markdown(summary['runner'])}"
        yield ""
        yield from host_lines(summary)
        yield ""
        yield f"![Completed throughput and delivery p99 across sizes](fix-json-ipc-{index}.svg)"
        for key, title in FORMATS:
            yield ""
            yield f"### {title}"
            yield ""
            yield from table(cells, key)


def line(x1, y1, x2, y2, color, width=1, opacity=1):
    return (f'<line x1="{x1:.2f}" y1="{y1:.2f}" x2="{x2:.2f}" y2="{y2:.2f}" '
            f'stroke="{color}" stroke-width="{width}" opacity="{opacity}"/>')


def label(x, y, value, size=14, color=INK, weight=400, anchor="start"):
    return (f'<text x="{x:.2f}" y="{y:.2f}" font-size="{size}" fill="{color}" '
            f'font-weight="{weight}" text-anchor="{anchor}">{escape(str(value))}</text>')


def axis(cells, metric):
    bounds = [ranges(cells, key, metric) for key in cells]
    low, high = min(row[0] for row in bounds), max(row[2] for row in bounds)
    if metric == DELIVERY and high / low >= 25:
        lo, hi = floor(log10(low)), ceil(log10(high))
        ticks = [10 ** tick for tick in range(lo, hi + 1)]
        return lambda value: (log10(value) - lo) / (hi - lo), ticks, "log scale"
    base = 10 ** floor(log10(high / 4))
    step = next(factor * base for factor in (1, 2, 2.5, 5, 10) if factor * base >= high / 4)
    count = ceil(high / step)
    return lambda value: value / (count * step), [i * step for i in range(count + 1)], ""


def panel(cells, format_, metric, heading, x, y, scale, ticks, axis_caption):
    left, right, top, bottom = x + 73, x + 462, y + 74, y + 266
    yield f'<rect x="{x}" y="{y}" width="497" height="309" rx="13" fill="#FFFFFF" stroke="{GRID}"/>'
    yield label(x + 20, y + 37, heading, 21, weight=700)
    if axis_caption:
        yield label(x + 473, y + 59, axis_caption, 11, MUTED, anchor="end")
    for tick in ticks:
        position = bottom - scale(tick) * (bottom - top)
        yield line(left, position, right, position, GRID)
        yield label(left - 10, position + 4, f"{tick:,.6g}", 12, MUTED, anchor="end")
    centers = [left + 24 + i * (right - left - 48) / (len(SIZES) - 1) for i in range(len(SIZES))]
    for size, center in zip(SIZES, centers):
        yield label(center, bottom + 24, f"{size:,} B", 13, MUTED, anchor="middle")
    for offset, (profile, name, color) in enumerate(PROFILES):
        points = []
        for size, center in zip(SIZES, centers):
            px = center + (offset - 1) * 10
            lo, mid, hi = ranges(cells, (format_, size, profile), metric)
            low_y, median_y, high_y = (bottom - scale(value) * (bottom - top) for value in (lo, mid, hi))
            points.append((px, median_y))
            yield line(px, low_y, px, high_y, color, 2, .48)
            yield line(px - 4, low_y, px + 4, low_y, color, 1, .55)
            yield line(px - 4, high_y, px + 4, high_y, color, 1, .55)
        coords = " ".join(f"{px:.2f},{py:.2f}" for px, py in points)
        yield f'<polyline points="{coords}" fill="none" stroke="{color}" stroke-width="2.5"/>'
        for size, (px, py) in zip(SIZES, points):
            lo, mid, hi = ranges(cells, (format_, size, profile), metric)
            tooltip = escape(f"{name} · {size:,} B · median {number(mid)} · range {number(lo)}–{number(hi)}")
            yield f'<circle cx="{px:.2f}" cy="{py:.2f}" r="4.5" fill="{color}" stroke="white"><title>{tooltip}</title></circle>'


def svg(summary, cells):
    yield '<svg xmlns="http://www.w3.org/2000/svg" width="1040" height="835" viewBox="0 0 1040 835" role="img" aria-labelledby="title description" font-family="system-ui, sans-serif">'
    yield '<title id="title">FIX and JSON IPC by payload size</title>'
    yield '<desc id="description">Completed throughput and delivery p99 for nanomsg and both Angaria modes. Points are medians across runs and whiskers span the observed ranges.</desc>'
    yield '<rect width="1040" height="835" fill="#F4F7F9"/>'
    yield label(20, 47, "FIX and JSON IPC by payload size", 33, weight=750)
    yield label(20, 77, f"{summary['runner']} · {summary['host']['cpu_model']}", 15, MUTED)
    for offset, (_, name, color) in enumerate(PROFILES):
        x = 25 + 183 * offset
        yield line(x, 104, x + 20, 104, color, 3)
        yield label(x + 27, 109, name, 14, color, 700)
    scales = {metric: axis(cells, metric) for metric, _ in METRICS}
    for fi, (format_, name) in enumerate(FORMATS):
        for mi, (metric, heading) in enumerate(METRICS):
            yield from panel(cells, format_, metric, f"{name} · {heading}", 15 + mi * 510, 129 + fi * 324, *scales[metric])
    yield label(20, 810, f"{summary['rounds']} attempts per point · Dots show medians · Whiskers show the full observed range", 13, MUTED)
    yield "</svg>"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("summaries", nargs="+", type=Path, help="Verified summary JSON files, one per runner")
    parser.add_argument("--output", type=Path, required=True, help="Directory for REPORT.md and SVG figures")
    args = parser.parse_args()
    runs = [load(path) for path in args.summaries]
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "REPORT.md").write_text("\n".join(report(runs)) + "\n", encoding="utf-8")
    for index, (summary, cells) in enumerate(runs, 1):
        (args.output / f"fix-json-ipc-{index}.svg").write_text("\n".join(svg(summary, cells)) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
