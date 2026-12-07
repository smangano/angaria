#!/usr/bin/env python3
"""Render independent AMD runner summaries as Markdown tables and SVG plots."""

import argparse
from importlib.util import module_from_spec, spec_from_file_location
from itertools import product
import json
from math import ceil, floor, isfinite
from pathlib import Path
import re
from statistics import median


ROOT = Path(__file__).resolve().parents[3]
PLOT_HELPER = ROOT / "benchmarks" / "results" / "milestone-9-transport" / "plot_history.py"
REVISIONS = ("baseline", "wide", "compact")
FORMATS = (("fix", "FIX"), ("json", "JSON"))
SIZES = (72, 1024)
CREDITS = (8, 64)
MODES = (("recover-none", "None"), ("recover-required", "Required"))
THROUGHPUT = "completed_messages_per_second"
LATENCY = "delivery_p99_ns"
CPU = "consumer_cpu_ns"


def cases():
    for (fmt, format_label), size, credits, (mode, mode_label) in product(FORMATS, SIZES, CREDITS, MODES):
        yield (fmt, size, credits, mode), (format_label, str(size), str(credits), mode_label)


def load_summary(path):
    summary = json.loads(path.read_text())
    host = summary["host"]
    if summary["format"] != "angaria-fix-json-amd-v1" or host["vendor"] != "AuthenticAMD" or host["arch"] != "x86_64":
        raise ValueError(f"{path} does not contain an AMD x86-64 timing summary")
    expected = {(*key, revision) for key, _ in cases() for revision in REVISIONS}
    index = {}
    rounds = set(range(1, summary["rounds"] + 1))
    for cell in summary["cells"]:
        key = tuple(cell[field] for field in ("format", "payload_bytes", "credits", "profile", "revision"))
        records = cell["run_metrics"]
        by_round = {row["round"]: row for row in records}
        if key in index or len(records) != len(rounds) or set(by_round) != rounds:
            raise ValueError(f"Duplicate cell or incomplete matched rounds: {key}")
        for row in records:
            for metric in (THROUGHPUT, LATENCY, CPU):
                value = row[metric]
                if not isfinite(value) or value <= 0:
                    raise ValueError(f"{key} has an invalid {metric} measurement")
        index[key] = by_round
    if set(index) != expected or summary["attempts"] != len(index) * len(rounds):
        raise ValueError(f"{path} has an incomplete measurement matrix")
    return summary, index


def change(index, key, revision, metric):
    base = index[(*key, "baseline")]
    candidate = index[(*key, revision)]
    return median(100 * (candidate[round_][metric] / baseline[metric] - 1) for round_, baseline in base.items())


def baseline(index, key, metric, divisor):
    runs = index[(*key, "baseline")].values()
    return median(row[metric] for row in runs) / divisor


def safe_text(value):
    return str(value).replace("|", r"\|").replace("\n", " ")


def table(headers, rows):
    text = ["| " + " | ".join(headers) + " |",
            "| " + " | ".join(["---"] * len(headers)) + " |"]
    return "\n".join([*text, *("| " + " | ".join(map(safe_text, row)) + " |" for row in rows)])


def performance_table(index):
    columns = ("Format", "Payload (B)", "Queue credits", "Ack",
               "Baseline throughput (k msg/s)", "Wide throughput Δ", "Compact throughput Δ",
               "Baseline delivery p99 (µs)", "Wide p99 Δ", "Compact p99 Δ")
    rows = []
    for key, labels in cases():
        values = list(labels)
        for metric in (THROUGHPUT, LATENCY):
            values.append(f"{baseline(index, key, metric, 1000):.2f}")
            values.extend(f"{change(index, key, revision, metric):+.1f}%" for revision in REVISIONS[1:])
        rows.append(values)
    return table(columns, rows)


def cpu_table(summary, index):
    columns = ("Format", "Payload (B)", "Queue credits", "Ack",
               "Baseline consumer CPU (ns/msg)", "Wide CPU Δ", "Compact CPU Δ")
    measured = 1024 if summary["smoke"] else 8192
    return table(columns, ((*labels, f"{baseline(index, key, CPU, measured):.1f}",
                            *(f"{change(index, key, variant, CPU):+.1f}%" for variant in REVISIONS[1:]))
                           for key, labels in cases()))


def assembly_table(summary, path):
    if path is None:
        return ""
    assembly = json.loads(path.read_text())
    rows = []
    for row in assembly["revisions"]:
        side = row["side"]
        if row["commit"] != summary["sources"][side]["commit"]:
            raise ValueError(f"Disassembly and timing revisions differ for {side}: {path}")
        hot = [symbol for symbol in row["symbols"]
               if symbol["function"] == "PublicationRecordView::destination_at" and ".cold" not in symbol["symbol"]]
        instructions = ", ".join(str(symbol["instructions"]) for symbol in hot)
        text = ", ".join(str(symbol["text_bytes"]) for symbol in hot)
        rows.append((side.title(), row["layout"]["view_bytes"], row["layout"]["view_alignment_bytes"],
                     text or "—", instructions or "—"))
    if tuple(row[0].lower() for row in rows) != REVISIONS:
        raise ValueError(f"Disassembly does not contain the three revisions in order: {path}")
    return table(("Revision", "Publication view (B)", "View alignment (B)",
                  "destination_at text (B)", "destination_at static instructions"), rows)


def runner_block(summary, index, assembly):
    label = safe_text(summary["runner"])
    model = safe_text(summary["host"]["cpu_model"])
    pins = " · ".join(f"{side} `{summary['sources'][side]['commit'][:12]}`" for side in REVISIONS)
    cpu_pair = ", ".join(map(str, summary["host"]["role_cpus"]))
    lines = [f"## {label} · {model}", "",
             f"{summary['rounds']} matched rounds per cell. Producer and consumer CPUs {cpu_pair}. {pins}.", "",
             "Baseline values are medians. Deltas are medians of within-round changes from baseline.", "",
             performance_table(index), "", "### Consumer CPU cost", "",
             "CPU time covers the measured receive phase, including acknowledgment in Required mode.", "",
             cpu_table(summary, index)]
    if assembly:
        lines.extend(("", "### GCC code and layout", "",
                      "Instruction counts describe linked code size. They do not measure retired instructions.", "",
                      assembly))
    return "\n".join(lines)


def load_plot_helper(path):
    spec = spec_from_file_location("amd_plot_history", path)
    module = module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def axis(values):
    low, high = min(0, *values), max(0, *values)
    step = next((item for item in (2, 5, 10, 20, 25, 50, 100, 200, 500, 1000)
                 if (high - low) / item <= 7), ceil((high - low) / 7))
    return tuple(range(floor(low / step) * step, max(step, ceil(high / step) * step) + 1, step))


def plot_metric(plot, helper, index, metric, title, x):
    y_top, y_bottom = 177, 878
    left, right = x + 131, x + 545
    points = [change(index, key, side, metric) for key, _ in cases() for side in REVISIONS[1:]]
    ticks = axis(points)

    def coord(value):
        return left + (value - ticks[0]) * (right - left) / (ticks[-1] - ticks[0])

    plot.rect(x, 130, 565, 790, "white", helper.GRID, radius=12)
    plot.text(x + 18, 159, title, size=20, weight=700)
    for tick in ticks:
        location = coord(tick)
        plot.line(location, y_top, location, y_bottom, helper.MUTED if tick == 0 else helper.GRID)
        plot.text(location, y_bottom + 23, f"{tick:+g}%" if tick else "0%", size=12,
                  color=helper.MUTED, anchor="middle")
    for number, (key, labels) in enumerate(cases()):
        fmt, size, credits, mode = labels
        y = 205 + number * 39 + (number // 2) * 7
        color = helper.NONE if mode == "None" else helper.REQUIRED
        if number % 2 == 0:
            plot.text(x + 18, y - 8, f"{fmt} · {size} B", size=13, weight=700)
            plot.text(x + 18, y + 10, f"{credits} credits", size=12, color=helper.MUTED)
        plot.text(x + 88, y + 4, "N" if mode == "None" else "R", size=11, color=color, weight=700)
        wide = coord(change(index, key, "wide", metric))
        compact = coord(change(index, key, "compact", metric))
        plot.line(wide, y - 4, compact, y + 4, color, opacity=0.5)
        plot.circle(wide, y - 4, 4.5, color)
        plot.rect(compact - 4.5, y - 0.5, 9, 9, color, radius=1)


def render_plot(summary, index, output, helper):
    model = summary["host"]["cpu_model"]
    runner = summary["runner"]
    plot = helper.Plot(1180, 940, f"Three receive variants · {runner}",
                       "Median matched percentage changes from baseline for FIX and JSON, by payload size, credit depth, and acknowledgment mode.")
    plot.rect(0, 0, 1180, 940, "#F4F7F9")
    plot.text(18, 42, f"Three receive variants · {runner}", size=29, weight=750)
    plot.text(18, 72, f"{model} · {summary['rounds']} matched rounds per cell", size=15, color=helper.MUTED)
    plot.circle(24, 103, 4.5, helper.MUTED)
    plot.text(36, 108, "Wide", size=14)
    plot.rect(98, 98.5, 9, 9, helper.MUTED, radius=1)
    plot.text(114, 108, "Compact", size=14)
    plot.text(204, 108, "None (N)", size=14, color=helper.NONE, weight=700)
    plot.text(288, 108, "Required (R)", size=14, color=helper.REQUIRED, weight=700)
    plot.text(434, 108, "Change from baseline · higher throughput and lower latency are better", size=14, color=helper.MUTED)
    plot_metric(plot, helper, index, THROUGHPUT, "Completed throughput Δ", 18)
    plot_metric(plot, helper, index, LATENCY, "Delivery p99 Δ", 597)
    plot.save(output)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--runner", action="append", nargs=2, metavar=("TIMING-JSON", "ASM-JSON-OR--"), required=True)
    parser.add_argument("--markdown", type=Path, required=True)
    parser.add_argument("--plot-directory", type=Path)
    parser.add_argument("--plot-helper", type=Path, default=PLOT_HELPER)
    options = parser.parse_args()
    blocks = []
    runners = set()
    helper = load_plot_helper(options.plot_helper) if options.plot_directory else None
    if options.plot_directory:
        options.plot_directory.mkdir(parents=True, exist_ok=True)
    for timing, asm in options.runner:
        summary, index = load_summary(Path(timing))
        label = summary["runner"]
        if not re.fullmatch(r"[A-Za-z0-9-]+", label) or label in runners:
            raise ValueError(f"Invalid or duplicate runner label: {label}")
        runners.add(label)
        block = runner_block(summary, index, assembly_table(summary, Path(asm) if asm != "-" else None))
        if helper:
            plot_name = f"{label}-variants.svg"
            render_plot(summary, index, options.plot_directory / plot_name, helper)
            block += f"\n\n![Paired timing changes on {label}]({plot_name})"
        blocks.append(block)
    options.markdown.write_text("\n\n".join(blocks) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
