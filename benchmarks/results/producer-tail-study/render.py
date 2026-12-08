"""Render matched producer-tail comparisons from reconstructed per-runner summaries."""
import argparse
import json
from math import ceil, floor
from pathlib import Path
from statistics import median
import sys

sys.path.insert(0, str(Path(__file__).resolve().parent.with_name("milestone-9-transport")))
from plot_history import GRID, INK, MUTED, NONE, REQUIRED, Plot


FORMATS = (("fix", "FIX"), ("json", "JSON"))
SIZES = (72, 256, 512, 1024)
PROFILES = (("recover-none", "None", NONE), ("recover-required", "Required", REQUIRED))
RATE = "completed_messages_per_second"
TAIL = "delivery_p99_ns"
ACK = "completion_p99_ns"
CONSUMER_CPU = "consumer_cpu_ns"
PRODUCER_CPU = "producer_cpu_ns"


def load(path):
    document = json.loads(path.read_text())
    cells = {}
    for cell in document["cells"]:
        key = (cell["format"], cell["payload_bytes"], cell["profile"], cell["revision"])
        rounds = {row["round"]: row for row in cell["run_metrics"]}
        if key in cells or len(rounds) != document["rounds"]:
            raise ValueError(f"Incomplete or repeated measurement cell in {path}: {key}")
        cells[key] = rounds
    return document, cells


def changes(cells, key, metric):
    old, new = (cells[(*key, revision)] for revision in ("base", "head"))
    if old.keys() != new.keys():
        raise ValueError(f"Missing adjacent revision: {key}")
    return [100 * (new[round_number][metric] / value[metric] - 1)
            for round_number, value in old.items()]


def report_section(document, cells, plot):
    host = document["host"]
    yield f"## {document['runner']} · {host['cpu_model']}"
    yield ""
    yield (f"{host['vendor']}, {host['arch']}. {document['attempts']} verified attempts. "
           f"Producer and consumer CPUs {', '.join(map(str, host['role_cpus']))}.")
    yield ""
    yield f"![Paired throughput and delivery p99 changes]({plot})"
    yield ""
    yield "| Payload | Bytes | Ack mode | Baseline → candidate completed throughput (k msg/s) | Paired throughput change | Baseline → candidate delivery p99 (µs) | Paired p99 change | Paired ack p99 change |"
    yield "| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |"
    for fixture, label in FORMATS:
        for size in SIZES:
            for profile, mode, _ in PROFILES:
                key = fixture, size, profile
                data = []
                for metric in (RATE, TAIL):
                    baseline, candidate = (
                        median(row[metric] / 1_000 for row in cells[(*key, revision)].values())
                        for revision in ("base", "head")
                    )
                    data.extend((f"{baseline:,.2f} → {candidate:,.2f}",
                                 f"{median(changes(cells, key, metric)):+.2f}%"))
                acknowledgment = f"{median(changes(cells, key, ACK)):+.2f}%" if mode == "Required" else "—"
                yield f"| {label} | {size:,} | {mode} | {' | '.join(data)} | {acknowledgment} |"


def panel(plot, x, metric, heading, direction, cells):
    plot.rect(x, 129, 533, 490, "white", GRID, radius=10)
    plot.text(x + 22, 164, heading, size=21, weight=700)
    plot.text(x + 510, 167, direction, size=12, color=MUTED, anchor="end")
    cases = [(fixture, label, size) for fixture, label in FORMATS for size in SIZES]
    values = {(fixture, size, profile): changes(cells, (fixture, size, profile), metric)
              for fixture, _, size in cases for profile, _, _ in PROFILES}
    low = min(-5, *(min(v) for v in values.values()))
    high = max(5, *(max(v) for v in values.values()))
    step = 2.5
    while ceil(high / step) - floor(low / step) > 10:
        step *= 2
    ticks = [i * step for i in range(floor(low / step), ceil(high / step) + 1)]

    def position(value):
        return x + 101 + 350 * (value - ticks[0]) / (ticks[-1] - ticks[0])

    for tick in ticks:
        point = position(tick)
        plot.line(point, 185, point, 568, GRID if tick else "#7F95A1", 1 if tick else 2)
        plot.text(point, 591, f"{tick:g}%", size=10, color=MUTED, anchor="middle")
    for index, (fixture, label, size) in enumerate(cases):
        row = 205 + index * 47
        plot.text(x + 22, row + 4, f"{label} {size:,} B", size=12, color=INK)
        for offset, (profile, _, color) in zip((-8, 8), PROFILES):
            lane = values[fixture, size, profile]
            middle = median(lane)
            height = row + offset
            left, right = position(min(lane)), position(max(lane))
            plot.line(left, height, right, height, color, 1.6, 0.65)
            plot.rect(position(middle) - 3, height - 3, 6, 6, color, radius=1)
            plot.text(x + 508, height + 4, f"{middle:+.1f}%", size=11, color=color, anchor="end")


def render(document, cells, path, title, panels):
    description = "Median percent changes from baseline and full ranges of matched pairs."
    plot = Plot(1110, 650, title, description)
    plot.rect(0, 0, 1110, 650, "#F4F7F9")
    plot.text(20, 43, title, size=30, weight=700)
    plot.text(20, 72, document["host"]["cpu_model"], size=16, color=MUTED)
    for position, (_, label, color) in enumerate(PROFILES):
        x = 23 + 170 * position
        plot.line(x, 99, x + 18, 99, color, 3)
        plot.text(x + 26, 103, f"Angaria {label}", size=14, color=color, weight=650)
    plot.text(1089, 102, "Markers show paired medians. Lines show the full pair range.", size=12, color=MUTED, anchor="end")
    for x, (metric, heading, direction) in zip((17, 561), panels, strict=True):
        panel(plot, x, metric, heading, direction, cells)
    plot.save(path)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("summaries", type=Path, nargs="+")
    options = parser.parse_args()
    options.output.mkdir(parents=True, exist_ok=True)
    sections = []
    for index, summary in enumerate(options.summaries, 1):
        document, cells = load(summary)
        filename = f"tail-validation-{index}.svg"
        render(document, cells, options.output / filename, "Producer tail validation",
               ((RATE, "Completed throughput change", "Higher is better"),
                (TAIL, "Delivery p99 change", "Lower is better")))
        cpu = f"tail-cpu-{index}.svg"
        render(document, cells, options.output / cpu, "Producer and consumer CPU per completion",
               ((PRODUCER_CPU, "Producer CPU change", "Lower is better"),
                (CONSUMER_CPU, "Consumer CPU change", "Lower is better")))
        sections.extend(report_section(document, cells, filename))
        sections.append("")
        sections.append(f"![Paired producer and consumer CPU changes]({cpu})")
        sections.append("")
    (options.output / "tables.md").write_text("\n".join(sections))


if __name__ == "__main__":
    main()
