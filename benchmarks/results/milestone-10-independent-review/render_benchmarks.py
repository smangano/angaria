#!/usr/bin/env python3
"""Render publication-ready graphs and tables from replay-verified PR #133 inputs."""
import argparse
import csv
import json
import os
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt
from matplotlib.lines import Line2D

BASE = "2a6306e1e0b6bd485bc52de332ab061bda05634f"
HEAD = "f8e64a552f5f5f563dbfcd6150e6e4ed0f040fee"
COLORS = {"nanomsg": "#B3550A", "none": "#15735E", "required": "#176DB2",
          "base": "#596573", "head": "#6A4C93", "control": "#8C959F"}
STYLES = {"base-static": ("--", "o"), "head-static": ("-", "o"),
          "base-shared": (":", "s"), "head-shared": ("-.", "s")}
LABELS = {"base-static": "Base static", "head-static": "PR static",
          "base-shared": "Base shared", "head-shared": "PR shared", "base-control": "Base repeat"}
METRICS = {
    "throughput": ("Completed throughput (kmsg/s)", 1000),
    "p50_ns": ("Delivery p50 (µs)", 1000),
    "p99_ns": ("Delivery p99 (µs)", 1000),
    "ack_p99_ns": ("Processing acknowledgment p99 (µs)", 1000),
    "scheduled_p99_ns": ("Scheduled delivery p99 (µs)", 1000),
    "cpu_ns": ("Worker CPU (ns per delivery)", 1),
    "retries": ("Producer retries per 16,384 messages", 1),
}
HOSTS = (("macos-arm64", "macOS ARM64"), ("linux-arm64", "Linux ARM64"))
plt.rcParams.update({"svg.hashsalt": "angaria-pr133", "svg.fonttype": "none",
                     "axes.spines.top": False, "axes.spines.right": False,
                     "axes.titlesize": 12, "axes.labelsize": 10, "font.size": 10})


def read(path):
    return json.loads(path.read_text())


def cells(path):
    document = read(path)
    grouped = {}
    for item in document["rows"]:
        request = item["request"]
        key = request["case"], request["profile"], request["build"]
        round_index = request["round"]
        rounds = grouped.setdefault(key, {})
        if round_index in rounds:
            raise ValueError(f"Duplicate round for {key}")
        rounds[round_index] = item["metrics"]
    if any(set(rounds) != set(range(1, 6)) for rounds in grouped.values()):
        raise ValueError(f"Every cell in {path} must have five verified rounds")
    return grouped


def window(grouped, key, metric):
    return [row[metric] for _, row in sorted(grouped[key].items())]


def middle(grouped, key, metric):
    return median(window(grouped, key, metric))


def paired_percent(grouped, base, head, metric):
    return [100 * (b / a - 1) for a, b in
            zip(window(grouped, base, metric), window(grouped, head, metric))]


def delta(grouped, base, head, metric):
    return median(paired_percent(grouped, base, head, metric))


def draw_line(ax, grouped, cases, labels, profile, build, metric):
    color = COLORS[profile.split("-")[-1]]
    style, marker = STYLES[build]
    if profile == "nanomsg":
        style, marker = "-", "D"
    single_positions = {("none", "base-static"): -0.38, ("none", "head-static"): -0.20,
                        ("required", "base-static"): 0.00, ("required", "head-static"): 0.18,
                        ("nanomsg", "base-static"): 0.36}
    x = [single_positions[(profile.split("-")[-1], build)]] if len(cases) == 1 else range(len(cases))
    rows = [window(grouped, (case, profile, build), metric) for case in cases]
    label, scale = METRICS[metric]
    values = [median(row) / scale for row in rows]
    ax.plot(x, values, linestyle=style, marker=marker, markersize=5,
            markerfacecolor="white" if build.startswith("base") and profile != "nanomsg" else color,
            color=color, linewidth=1.6)
    ax.set_xticks(list(x), labels)
    ax.set_ylabel(label)


def save(fig, output, name):
    path = output / name
    fig.savefig(path, bbox_inches="tight", pad_inches=0.18, metadata={"Date": None})
    path.write_text("\n".join(line.rstrip() for line in path.read_text().splitlines()) + "\n")
    if directory := os.environ.get("ANGARIA_BENCHMARK_PREVIEW"):
        fig.savefig(Path(directory) / name.replace(".svg", ".png"), dpi=95, bbox_inches="tight")
    plt.close(fig)


def grid(title, rows, columns, size):
    fig, axes = plt.subplots(rows, columns, figsize=size, layout="constrained", squeeze=False)
    fig.suptitle(title, fontsize=16, fontweight="bold")
    for ax in axes.flat:
        ax.grid(axis="y", linestyle=":", color="#D2D8DC")
        ax.set_axisbelow(True)
    return fig, axes


def legend(fig, linkage=False):
    profiles = [Line2D([0], [0], color=COLORS[name], linewidth=3, label=label)
                for name, label in (("nanomsg", "nanomsg 1.3.0"), ("none", "Angaria None"),
                                    ("required", "Angaria Required"))]
    styles = [Line2D([0], [0], color="#51606D", linestyle=style, marker=marker,
                     label=LABELS[build]) for build, (style, marker) in STYLES.items()
              if linkage or build.endswith("static")]
    fig.legend(handles=profiles + styles, frameon=False, fontsize=9, loc="outside lower center", ncols=7)


def recorded_graph(output, slug, name, grouped):
    fig, axes = grid(f"Recorded fixed-size IPC — {name}", 2, 3, (13, 7.1))
    for row, rate in enumerate((0, 100000)):
        cases = [f"fixed-{size}-{rate}" for size in (64, 1024)]
        for column, metric in enumerate(("throughput", "p99_ns",
                                         "ack_p99_ns" if rate == 0 else "scheduled_p99_ns")):
            ax = axes[row][column]
            ax.set_title(("Saturation" if rate == 0 else "Paced at 100,000 offers/s"))
            if metric == "scheduled_p99_ns":
                ax.set_yscale("log")
            for profile in ("strict-none", "strict-required"):
                if metric == "ack_p99_ns" and profile != "strict-required":
                    continue
                for build in STYLES:
                    draw_line(ax, grouped, cases, ["64 B", "1,024 B"], profile, build, metric)
            if metric != "ack_p99_ns":
                draw_line(ax, grouped, cases, ["64 B", "1,024 B"], "nanomsg", "base-static", metric)
            if rate and metric == "throughput":
                ax.set_ylim(0, 110)
                ax.axhline(100, color="#8C959F", linestyle=":", linewidth=1, zorder=1)
    legend(fig, linkage=True)
    save(fig, output, f"recorded-{slug}.svg")


def text_graph(output, slug, name, grouped):
    fig, axes = grid(f"Pre-encoded text and mixed-size IPC — {name}", 3, 3, (13, 9.2))
    groups = [("FIX TagValue", "fix", (72, 256, 512, 1024)), ("JSON", "json", (72, 256, 512, 1024)),
              ("Mixed bytes", "mixed", (1024,))]
    for row, (title, workload, sizes) in enumerate(groups):
        cases = [f"{workload}-{size}" for size in sizes]
        labels = [f"{size:,} B" for size in sizes] if workload != "mixed" else ["64 / 129 / 511 / 1,024 B"]
        for column, metric in enumerate(("throughput", "p99_ns", "ack_p99_ns")):
            ax = axes[row][column]
            ax.set_title(title)
            if workload == "mixed":
                ax.set_xlim(-0.65, 0.65)
            if metric == "p99_ns":
                ax.set_yscale("log")
            for profile in ("recover-none", "recover-required"):
                if metric == "ack_p99_ns" and profile != "recover-required":
                    continue
                for build in ("base-static", "head-static"):
                    draw_line(ax, grouped, cases, labels, profile, build, metric)
            if metric != "ack_p99_ns":
                draw_line(ax, grouped, cases, labels, "nanomsg", "base-static", metric)
    legend(fig)
    save(fig, output, f"text-and-mixed-{slug}.svg")


def bars(ax, names, series):
    step = 0.78 / len(series)
    for index, (label, color, values) in enumerate(series):
        positions = [i + (index - (len(series) - 1) / 2) * step for i in range(len(names))]
        ax.bar(positions, values, width=step * 0.92, label=label, color=color, zorder=3)
    ax.set_xticks(range(len(names)), names)


def ephemeral_graph(output, hosts):
    fig, axes = grid("Ephemeral QueueFull — base, PR, and same-binary control", 2, 4, (15, 6.8))
    workloads = ("ephemeral-1-0", "ephemeral-64-0", "ephemeral-64-100000")
    for index, (_, host) in enumerate(HOSTS):
        grouped = hosts[index][0]
        for column, metric in enumerate(("throughput", "p99_ns", "cpu_ns", "retries")):
            ax = axes[index][column]
            ax.set_title(host)
            label, scale = METRICS[metric]
            ax.set_ylabel(label)
            series = [(LABELS[build], color, [middle(grouped, (case, "ephemeral-none", build), metric) / scale
                       for case in workloads]) for build, color in (
                       ("base-static", COLORS["base"]), ("head-static", COLORS["none"]),
                       ("base-control", COLORS["control"]))]
            bars(ax, ["1 credit", "64 credits", "64 paced"], series)
            if index == 0 and column == 0:
                ax.legend(frameon=False, fontsize=8)
    save(fig, output, "ephemeral-queuefull.svg")


def operator_graph(output, hosts):
    fig, axes = grid("Operator pressure and rendered replay — Milestone 10 base versus PR #133",
                     2, 4, (15, 7.0))
    metrics = (("pressure", "cold_ns", 1000000, "First pressure query (ms)", "Queues"),
               ("pressure", "warm_ns", 1000000, "Repeated pressure query (ms)", "Queues"),
               ("pressure", "peak_rss_bytes", 1048576, "Peak resident memory (MiB)", "Queues"),
               ("render", "render_ns", 1000000, "Render 1,000 records (ms)", "Registered Fields"))
    for index, (_, host) in enumerate(HOSTS):
        measurements = hosts[index][2]
        for column, (operation, field, scale, label, units) in enumerate(metrics):
            ax = axes[index][column]
            ax.set_title(host)
            ax.set_ylabel(label)
            ax.set_xlabel(units)
            current = [row for row in measurements if row["operation"] == operation]
            series = [(label, COLORS[color], [row["medians"][lane][field] / scale for row in current])
                      for lane, color, label in (("baseline", "base", "Milestone 10 base"),
                                                 ("candidate", "head", "PR #133"))]
            bars(ax, [str(row["size"]) for row in current], series)
            if index == 0 and column == 0:
                ax.legend(frameon=False, fontsize=8)
    save(fig, output, "operator-scaling.svg")


def queuefull_repeat_graph(output, rows):
    fig, axes = grid("macOS ARM64 QueueFull confirmation", 1, 4, (15, 3.9))
    definitions = (
        ("verified_per_second", "Completed throughput (Mmsg/s)", 1000000),
        ("delivery_p99_ns", "Delivery p99 (µs)", 1000),
        ("producer_cpu_ns_per_publication", "Producer CPU (ns per delivery)", 1),
        ("queue_full_retries", "Producer retries per 16,384 messages", 1),
    )
    for ax, (field, label, scale) in zip(axes[0], definitions):
        ax.set_ylabel(label)
        series = [
            (name, COLORS[color], [row["metrics"][field][lane] / scale for row in rows])
            for lane, color, name in (("baseline", "base", "Milestone 10 base"),
                                      ("candidate", "none", "PR #133"),
                                      ("control", "control", "Base repeat"))
        ]
        bars(ax, ["1 credit", "64 credits", "64 paced"], series)
    fig.legend(handles=[Line2D([0], [0], color=COLORS[key], linewidth=5, label=label)
                        for key, label in (("base", "Milestone 10 base"), ("none", "PR #133"),
                                           ("control", "Base repeat"))],
               loc="outside lower center", frameon=False, ncols=3)
    save(fig, output, "ephemeral-macos-repeat.svg")


def graph(output, hosts, repeat):
    for (slug, name), (core, text, _) in zip(HOSTS, hosts):
        recorded_graph(output, slug, name, core)
        text_graph(output, slug, name, text)
    ephemeral_graph(output, hosts)
    operator_graph(output, hosts)
    queuefull_repeat_graph(output, repeat)


def csv_report(output, hosts):
    with (output / "benchmark-cells.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["platform", "case", "profile", "build", "metric", "unit", "median", "minimum", "maximum"])
        for (_, name), (core, text, _) in zip(HOSTS, hosts):
            for grouped in (core, text):
                for key, rounds in sorted(grouped.items()):
                    for metric, (label, scale) in METRICS.items():
                        if rounds[1].get(metric) is not None:
                            measurements = [value / scale for value in window(grouped, key, metric)]
                            writer.writerow([name, *key, metric, label, *[f"{value:.7g}" for value in
                                            (median(measurements), min(measurements), max(measurements))]])


def absolute(grouped, key, metric):
    return middle(grouped, key, metric) / METRICS[metric][1]


def markdown(output, hosts, repeat):
    lines = ["# PR #133 matched benchmarks", "",
             f"Milestone 10 base `{BASE}` (0.10.14) and PR #133 `{HEAD}` (0.10.15).",
             "Both revisions used same-host Release builds with diagnostics disabled. The report plots medians across five independent runs per cell. Percent changes are medians of within-round PR/base changes. The CSV gives the full measured ranges, including p50, acknowledgment, scheduled latency, retries, and CPU when available.",
             "", "[Finding-by-finding report](REPORT.md) · [Complete benchmark table](benchmark-cells.csv) · [Archive and replay](BENCHMARK-ARCHIVE.md)", "",
             "## Results that affect review", "",
             "- Static saturated fixed-message throughput changed by about −2% to +1.4% across both hosts. Linux ARM64 had a 22% paired delivery p99 increase in 64-byte None, with four of five rounds higher. The separate absolute medians were 54.72 and 57.96 µs. The five paired changes ranged from −45.8% to +46.6%.",
             "- On Linux ARM64, PR None completed 1.08–1.63× nanomsg throughput across the eight FIX and JSON size cells. Delivery p99 was lower at 256–1,024 bytes, and higher for both 72-byte cases. macOS ARM64 results depended on format and size. Large PR/base shifts in individual text cells varied across rounds.",
             "- The macOS one-credit throughput loss repeated in all nine pairs across two cohorts. The 64-credit p99 increase from the first cohort did not separate from same-binary variation in the repeat. Linux ARM64 one-credit throughput improved 4.0%.",
             "- The 512-Queue operator case used about 86% less peak memory on macOS ARM64 and 80% less on Linux ARM64. Rendering 1,000 records against 512 registered Fields fell from 17.88 to 1.18 ms on macOS ARM64 and from 52.96 to 3.68 ms on Linux ARM64, with byte-identical output.",
             "", "The expected effect is lower operator memory and render cost. The recorded workload serves as a steady-state regression check. The QueueFull diagnostic change was intended to reduce allocation work, and the original qualification measured zero allocations across 1,000 rejections. The end-to-end retry workload can respond differently.",
             "", "## Reading the comparisons", "",
             "- **Completed throughput** counts validated messages. **Delivery p99** starts at logical send and ends on receive return. **Scheduled delivery p99** also counts delay from the intended offer time. **Processing acknowledgment p99** applies to Required mode.",
             "- **Angaria None** records accepted messages. **Angaria Required** also confirms consumer processing. **nanomsg 1.3.0** uses PUSH/PULL IPC without either guarantee. The nanomsg buffer and Angaria Queue credits represent different backpressure mechanisms.",
             "- Each fixed or ephemeral attempt in the main matrix verifies 16,384 measured messages after 512 warmups. Each text or mixed attempt verifies 8,192 measured messages after 512 warmups. Exact source, per-attempt commands, binary hashes, original samples, and verifier output are archived.",
             "- Linux used different physical cores for producer and consumer, CPUs 120 and 121. Its coordinator ran on CPU 122. macOS used native scheduling. Values compare revisions on the same host.", "",
             "## Recorded IPC against nanomsg", "",
             "Fixed payloads cover 64 and 1,024 bytes at saturation and at 100,000 offered messages/s. A 64-credit Queue was used for both Angaria modes. Base and PR each include static and shared builds. The tables show static results and the graphs and CSV include both linkage modes.", ""]
    for (slug, name), (core, _, _) in zip(HOSTS, hosts):
        lines += [f"### {name}", "", f"![Recorded IPC throughput and latency on {name}](recorded-{slug}.svg)", "",
                  "| Payload | Offer rate | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |",
                  "| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
        for size in (64, 1024):
            for rate in (0, 100000):
                case = f"fixed-{size}-{rate}"
                for mode in ("none", "required"):
                    base, head = [(case, "strict-" + mode, f"{lane}-static") for lane in ("base", "head")]
                    nano = (case, "nanomsg", "base-static")
                    rate_label = f"{rate:,}/s" if rate else "Saturation"
                    lines.append(f"| {size:,} B | {rate_label} | {mode.title()} | " + " | ".join(
                        f"{absolute(core, key, metric):,.2f}" if key else f"{delta(core, base, head, metric):+.1f}%"
                        for metric in ("throughput", "p99_ns") for key in (base, head, None, nano)) + " |")
        lines.append("")
    lines += ["## FIX, JSON, and mixed bytes against nanomsg", "",
              "FIX TagValue and JSON are pre-encoded and sized at 72, 256, 512, and 1,024 bytes. Angaria uses the bounded FIX TagValue format for FIX and bounded OpaqueBytes for JSON. Encoding and parsing are outside timing. The mixed workload interleaves 64, 129, 511, and 1,024 bytes and uses precomputed payloads. The same benchmark fixture is applied to both revisions. All these runs are saturated and static.", ""]
    for (slug, name), (_, grouped, _) in zip(HOSTS, hosts):
        lines += [f"### {name}", "", f"![FIX, JSON and mixed-byte throughput and latency on {name}](text-and-mixed-{slug}.svg)", "",
                  "| Workload | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |",
                  "| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"]
        workloads = [(f"{kind}-{size}", f"{kind.upper()} {size:,} B")
                     for kind in ("fix", "json") for size in (72, 256, 512, 1024)] + [("mixed-1024", "Mixed bytes")]
        for case, label in workloads:
            for mode in ("none", "required"):
                base, head = [(case, f"recover-{mode}", f"{lane}-static") for lane in ("base", "head")]
                nano = (case, "nanomsg", "base-static")
                lines.append(f"| {label} | {mode.title()} | " + " | ".join(
                    f"{absolute(grouped, key, metric):,.2f}" if key else f"{delta(grouped, base, head, metric):+.1f}%"
                    for metric in ("throughput", "p99_ns") for key in (base, head, None, nano)) + " |")
        lines.append("")
    lines += ["## Static and shared linkage", "",
              "Shared/static comparisons use the same workload and completion boundary on each revision. Positive p99 change means a longer tail. The original Linux linkage experiment remains in the [initial report](REPORT.md).", "",
              "| Platform | Angaria mode | Build | 64 B saturated shared throughput vs static | 64 B saturated shared p99 vs static | 1,024 B saturated shared throughput vs static | 1,024 B saturated shared p99 vs static |",
              "| --- | --- | --- | ---: | ---: | ---: | ---: |"]
    for (_, name), (core, _, _) in zip(HOSTS, hosts):
        for mode in ("none", "required"):
            for revision in ("base", "head"):
                changes = [delta(core, (f"fixed-{size}-0", f"strict-{mode}", f"{revision}-static"),
                                 (f"fixed-{size}-0", f"strict-{mode}", f"{revision}-shared"), metric)
                           for size in (64, 1024) for metric in ("throughput", "p99_ns")]
                label = "Milestone 10 base" if revision == "base" else "PR #133"
                lines.append(f"| {name} | {mode.title()} | {label} | " + " | ".join(
                    f"{value:+.1f}%" for value in changes) + " |")
    lines += ["", "## Ephemeral QueueFull", "",
              "The one-credit case forces the producer to encounter QueueFull. The 64-credit cases measure saturation and 100,000 offered messages/s. The Base repeat runs the same executable as the Base and shows trial-to-trial variation. Use the recorded IPC comparisons for the nanomsg reference. The retry counts in this section apply to Angaria’s QueueFull result. Ephemeral p99 changes use absolute time because the macOS clock can report the same timestamp at offer and receipt.", "",
              "![Ephemeral QueueFull throughput, latency, CPU and retries](ephemeral-queuefull.svg)", "",
              "| Platform | Workload | PR throughput change | Base repeat throughput variation | PR delivery p99 change (µs) | Base repeat p99 variation (µs) | PR CPU per delivery change |",
              "| --- | --- | ---: | ---: | ---: | ---: | ---: |"]
    for (_, name), (core, _, _) in zip(HOSTS, hosts):
        labels = (("ephemeral-1-0", "One credit, saturation"), ("ephemeral-64-0", "64 credits, saturation"),
                  ("ephemeral-64-100000", "64 credits, paced"))
        for case, title in labels:
            base, head, control = [(case, "ephemeral-none", build) for build in
                                   ("base-static", "head-static", "base-control")]
            values = [f"{delta(core, base, head, 'throughput'):+.1f}%",
                      f"{median(abs(delta_pct) for delta_pct in paired_percent(core, base, control, 'throughput')):.1f}%"]
            baseline_p99 = window(core, base, "p99_ns")
            changes = [median(b - a for a, b in zip(baseline_p99, window(core, head, "p99_ns"))),
                       median(abs(b - a) for a, b in zip(baseline_p99, window(core, control, "p99_ns")))]
            values += [f"{changes[0] / 1000:+.2f}", f"{changes[1] / 1000:.2f}"]
            values.append(f"{delta(core, base, head, 'cpu_ns'):+.1f}%")
            lines.append(f"| {name} | {title} | " + " | ".join(values) + " |")
    lines += ["", "### Independent macOS QueueFull repeat", "",
              "The repeat used the checked-in QueueFull protocol with 2,048 warmups and 16,384 measured messages. Each cell had four base/PR pairs and a same-binary control. The stable one-credit throughput loss coincided with more producer retries and more producer CPU per delivery. Each rejected offer takes the worker through a yield before retrying the same ID. The cause of the extra retries remains open.",
              "", "![Mac confirmation of the QueueFull throughput and latency results](ephemeral-macos-repeat.svg)", "",
              "| Workload | Base throughput (Mmsg/s) | PR throughput (Mmsg/s) | Paired throughput change | Base p99 (µs) | PR p99 (µs) | Base repeat p99 (µs) |",
              "| --- | ---: | ---: | ---: | ---: | ---: | ---: |"]
    for name, row in zip(("One credit, saturation", "64 credits, saturation", "64 credits, paced"), repeat):
        throughput = row["metrics"]["verified_per_second"]
        latency = row["metrics"]["delivery_p99_ns"]
        lines.append(f"| {name} | {throughput['baseline']/1000000:.3f} | {throughput['candidate']/1000000:.3f} | "
                     f"{throughput['paired_change_pct']:+.1f}% | {latency['baseline']/1000:.1f} | "
                     f"{latency['candidate']/1000:.1f} | {latency['control']/1000:.1f} |")
    retries = repeat[0]["metrics"]["queue_full_retries"]["paired_change_pct"]
    cpu = repeat[0]["metrics"]["producer_cpu_ns_per_publication"]["paired_change_pct"]
    lines += ["", f"One-credit retry counts increased {retries:.1f}% and producer CPU per completed delivery increased {cpu:.1f}% by paired medians. At 64 credits the PR latency median was 2 µs and the base-repeat median was 3 µs.",
              "", "## Operator pressure and rendered replay", "",
              "Pressure measures the first query, the immediate repeat, and peak process resident memory at 4, 64, and 512 Queues. Replay renders 1,000 records with 1, 64, or 512 registered Fields and one Field in each replayed schema. All render outputs were byte-identical between revisions. These Registry and replay measurements apply to Angaria.", "",
              "![Cold and repeated pressure time, peak resident memory, and replay rendering](operator-scaling.svg)", "",
              "| Platform | Peak RSS at 512 Queues (MiB), base → PR | First pressure at 512 Queues (ms), base → PR | Replay with 512 Fields (ms), base → PR |",
              "| --- | ---: | ---: | ---: |"]
    for (_, name), (_, _, rows) in zip(HOSTS, hosts):
        def pair(operation, metric, scale):
            row = next(row for row in rows if row["operation"] == operation and row["size"] == 512)
            return " → ".join(f"{row['medians'][lane][metric] / scale:.2f}" for lane in ("baseline", "candidate"))
        lines.append(f"| {name} | {pair('pressure', 'peak_rss_bytes', 1048576)} | {pair('pressure', 'cold_ns', 1000000)} | {pair('render', 'render_ns', 1000000)} |")
    (output / "BENCHMARKS.md").write_text("\n".join(lines) + "\n")


if __name__ == "__main__":
    arguments = argparse.ArgumentParser(description=__doc__)
    arguments.add_argument("restored", type=Path)
    arguments.add_argument("output", type=Path)
    options = arguments.parse_args()
    platform_data = [(cells(path / "core" / "verified.json"), cells(path / "text" / "verified.json"),
                      read(path / "operator" / "summary.json"))
                     for slug, _ in HOSTS for path in [options.restored / slug]]
    options.output.mkdir(parents=True, exist_ok=True)
    repeat = read(options.restored / "macos-arm64" / "queuefull-repeat" / "summary.json")
    graph(options.output, platform_data, repeat)
    csv_report(options.output, platform_data)
    markdown(options.output, platform_data, repeat)
