#!/usr/bin/env python3
"""Replay the Step 7.6 native qualification and render its report figures and tables."""

import argparse
import json
from pathlib import Path

import credit_wait_study


TRANSPORT_CASES = {
    "stalled-b64": "Stalled, 1 credit, 64 B",
    "burst-b256": "Bursts, 4 credits, 256 B",
    "long-b64": "Long stream, 64 credits, 64 B",
    "high-credit-b1024": "High credit, 512 credits, 1,024 B",
    "ordinary-direct": "Immediate direct, 64 B",
    "ordinary-publishing": "Immediate Publishing, two routes, 64 B",
}
FOCUS_CASES = {
    "full-queue-idle": "Producer with a full Queue",
    "empty-source-idle": "Consumer with an empty Source",
}
PLOT_CASES = {
    "long-b64": "Long stream\n64 B",
    "high-credit-b1024": "512 credits\n1,024 B",
    "ordinary-direct": "Immediate direct\n64 B",
    "ordinary-publishing": "Publishing\n64 B · 2 routes",
}
COLORS = {"None": "#15735E", "Required": "#176DB2", "nanomsg": "#B3550A"}
EDGE = "#25343D"
HATCHES = {"spin": "", "eventfd": "///", "socket": ""}
MARKERS = {"spin": "o", "eventfd": "D", "socket": "s"}
BACKEND_NAMES = {"spin": "Spin", "eventfd": "EventFd", "socket": "IPC socket"}
TRANSPORT_FIELDS = (
    ("completed_messages_per_second", "Verified throughput (k completions/s)", 1000),
    ("delivery_p99_ns", "Delivery p99 (µs)", 1000),
    ("acknowledgment_p99_ns", "Acknowledgment p99 (µs)", 1000),
)
FOCUS_FIELDS = (
    ("idle_cpu_pct", "Idle CPU (%)", 1),
    ("stop_to_return_p99_ns", "Stop-to-return p99 (µs)", 1000),
    ("deadline_overshoot_p99_ns", "Deadline overshoot p99 (µs)", 1000),
)


def mode_name(profile):
    return profile.split("-")[-1].title() if profile != "nanomsg" else profile


def case_lanes(summary, case, only_candidate=False):
    order = {"spin": 0, "eventfd": 1, "socket": 2}
    lanes = []
    for lane, record in summary[case].items():
        revision, backend, _, profile = lane.split()
        if only_candidate and revision != "candidate":
            continue
        lanes.append((backend, mode_name(profile), revision, record))
    return sorted(lanes, key=lambda row: (order[row[0]], row[1], row[2] != "baseline"))


def draw_panel(axis, summary, host, cases, field, log_latency):
    metric, title, divisor = field
    groups = [
        [(backend, mode, record[metric])
         for backend, mode, _, record in case_lanes(summary, case, only_candidate=True) if metric in record]
        for case in cases
    ]
    if log_latency:
        if any(value["min"] <= 0 for group in groups for _, _, value in group):
            axis.set_yscale("symlog", linthresh=1)
            title += " · log above 1 µs"
        else:
            axis.set_yscale("log")
            title += " · log scale"
    for position, matching in enumerate(groups):
        width = min(0.76 / len(matching), 0.32) if matching else 0
        for index, (backend, mode, value) in enumerate(matching):
            median = value["median"] / divisor
            extent = [[median - value["min"] / divisor], [value["max"] / divisor - median]]
            offset = (index - (len(matching) - 1) / 2) * width
            if log_latency:
                axis.errorbar(position + offset, median, yerr=extent, fmt=MARKERS[backend], capsize=3,
                              color=COLORS[mode], markeredgecolor=EDGE, markeredgewidth=0.5, markersize=6)
            else:
                axis.bar(position + offset, median, width=width, color=COLORS[mode], edgecolor=EDGE,
                         hatch=HATCHES[backend], yerr=extent, capsize=2, linewidth=0.7)
    axis.set_xticks(range(len(cases)), list(cases.values()), fontsize=9)
    axis.set_xlim(-0.5, len(cases) - 0.5)
    if axis.get_yscale() != "log":
        axis.set_ylim(bottom=0)
    axis.set_title(f"{host} · {title}", fontsize=11)
    axis.set_axisbelow(True)
    axis.grid(axis="y", alpha=0.25)


def render_figure(plt, output, observations, cases, fields, title, legend, log_latency=False):
    figure, axes = plt.subplots(len(observations), len(fields), figsize=(15, 6.8), layout="constrained", squeeze=False)
    for row, (host, summary) in enumerate(observations):
        for axis, field in zip(axes[row], fields):
            draw_panel(axis, summary, host, cases, field, log_latency and field[0].endswith("_p99_ns"))
    figure.legend(handles=legend, loc="outside lower center", ncols=len(legend), frameon=False)
    figure.suptitle(title + "\nCandidate medians and full run ranges", fontsize=13)
    figure.savefig(output, dpi=150)
    plt.close(figure)


def render_figures(output, observations):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.patches import Patch

    policy_legend = [Patch(facecolor=COLORS[mode], edgecolor=EDGE, label=label)
                     for mode, label in (("None", "Angaria None"), ("Required", "Angaria Required"),
                                         ("nanomsg", "nanomsg"))]
    eventfd_legend = Line2D([], [], linestyle="none", marker=MARKERS["eventfd"], color=EDGE,
                           label="EventFd (hatched bar or diamond)")
    render_figure(plt, output / "native-wait-transport.png", observations, PLOT_CASES, TRANSPORT_FIELDS,
                  "Step 7.6 native transport", [*policy_legend, eventfd_legend], log_latency=True)

    focus_labels = {"full-queue-idle": "Producer\nFull Queue", "empty-source-idle": "Consumer\nEmpty Source"}
    focus_legend = [Patch(facecolor=COLORS["None"], edgecolor=EDGE, hatch=HATCHES[backend], label=BACKEND_NAMES[backend])
                    for backend in ("spin", "eventfd")]
    render_figure(plt, output / "native-wait-endpoints.png", observations, focus_labels, FOCUS_FIELDS,
                  "Step 7.6 focused endpoint waits · Angaria None", focus_legend)


def lane_values(observations, cases):
    return [(host, label, revision.capitalize(), BACKEND_NAMES[backend], mode, record)
            for host, summary in observations for case, label in cases.items()
            for backend, mode, revision, record in case_lanes(summary, case)]


def table(headings, rows, label_columns):
    divider = ["---"] * label_columns + ["---:"] * (len(headings) - label_columns)
    return "\n".join("| " + " | ".join(row) + " |" for row in [headings, divider, *rows])


def median(record, field, divisor=1, decimals=2):
    if field not in record:
        return "—"
    return f"{record[field]['median'] / divisor:,.{decimals}f}"


def paired_change(record, field):
    metrics = record.get("comparison", {}).get("paired_change_percent", {})
    if field not in metrics:
        return "—"

    def percentage(value):
        return f"{value:+.1f}%" if abs(value) >= 0.05 else "0.0%"

    value = metrics[field]
    return f"{percentage(value['median'])} ({percentage(value['min'])} to {percentage(value['max'])})"


def report_tables(observations):
    """Format deterministic Markdown from metrics already reconstructed from raw rows."""
    transport = lane_values(observations, TRANSPORT_CASES)
    focus = lane_values(observations, FOCUS_CASES)
    labels = ["Host", "Workload", "Revision", "Backend", "Ack mode"]
    transport_header = labels + ["Verified completions per run", "Verified route deliveries per run"]
    transport_header += [label for _, label, _ in TRANSPORT_FIELDS] + ["Producer CPU (%)", "Consumer CPU (%)"]
    medians = [
        [*key, median(record, "verified_messages", decimals=0),
         median(record, "verified_routes" if "verified_routes" in record else "verified_messages", decimals=0),
         *(median(record, name, divisor) for name, _, divisor in TRANSPORT_FIELDS),
         median(record, "producer_cpu_pct"), median(record, "consumer_cpu_pct")]
        for *key, record in transport
    ]

    wake_fields = (
        ("proven_credit_waits", "Sends pending before qualifying credit return per run", 1, 0),
        ("credit_to_accept_lower_p99_ns", "Credit-to-accept p99 lower bound (µs)", 1000, 2),
        ("credit_to_accept_upper_p99_ns", "Credit-to-accept p99 upper bound (µs)", 1000, 2),
        ("first_of_burst_samples", "First-of-burst messages per run", 1, 0),
        ("first_of_burst_pending_receives", "First-of-burst messages with a pending receive per run", 1, 0),
        ("first_of_burst_delivery_p99_ns", "Pending receive first-of-burst delivery p99 (µs)", 1000, 2),
    )
    wakes = [[*key, *(median(record, name, divisor, decimals) for name, _, divisor, decimals in wake_fields)]
             for *key, record in transport if "proven_credit_waits" in record]

    focus_rows = [[*key, *(median(record, name, divisor) for name, _, divisor in FOCUS_FIELDS)]
                  for *key, record in focus]
    paired_labels = ["Host", "Workload", "Backend", "Ack mode"]
    paired_transport = [
        [host, case, backend, mode, *(paired_change(record, name) for name, _, _ in TRANSPORT_FIELDS)]
        for host, case, _, backend, mode, record in transport if "comparison" in record
    ]
    paired_focus = [
        [host, case, backend, mode, *(paired_change(record, name) for name, _, _ in FOCUS_FIELDS)]
        for host, case, _, backend, mode, record in focus if "comparison" in record
    ]

    sections = [
        ("Transport medians", table(transport_header, medians, len(labels))),
        ("Credit return and receive wake medians", table(labels + [field[1] for field in wake_fields], wakes, len(labels))),
        ("Focused deadline and cancellation medians",
         table(labels + [field[1] for field in FOCUS_FIELDS], focus_rows, len(labels))),
        ("Paired transport changes",
         table(paired_labels + [field[1] for field in TRANSPORT_FIELDS], paired_transport, len(paired_labels))),
        ("Paired focused wait changes",
         table(paired_labels + [field[1] for field in FOCUS_FIELDS], paired_focus, len(paired_labels))),
    ]
    return "\n\n".join(f"### {heading}\n\n{rows}" for heading, rows in sections) + "\n"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("inputs", type=Path, nargs=2)
    parser.add_argument("--output-dir", type=Path, required=True)
    args = parser.parse_args()

    manifests = [json.loads((directory / "manifest.json").read_text()) for directory in args.inputs]
    if not all(manifest["options"].get("native_qualification") and not manifest["options"]["smoke"]
               for manifest in manifests):
        parser.error("Supply both formal native qualification cohorts")
    revisions = [tuple(manifest["builds"][rev]["commit"] for rev in ("baseline", "candidate")) for manifest in manifests]
    if revisions[0] != revisions[1] or manifests[0]["host"]["label"] == manifests[1]["host"]["label"]:
        parser.error("Supply two hosts with the same matched revision pair")

    observations = [credit_wait_study.verify(directory) for directory in args.inputs]
    args.output_dir.mkdir(parents=True, exist_ok=True)
    render_figures(args.output_dir, observations)
    (args.output_dir / "native-wait-tables.md").write_text(report_tables(observations))


if __name__ == "__main__":
    main()
