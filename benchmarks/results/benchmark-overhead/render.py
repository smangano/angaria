#!/usr/bin/env python3
"""Aggregate the paired timing cohorts and render platform-specific performance figures."""
import argparse
from collections import defaultdict
import math
from pathlib import Path
import re
from statistics import median

import overhead as study

COLORS = {"recover-none": "#15735E", "recover-required": "#176DB2", "nanomsg": "#B3550A"}
NAMES = {"recover-none": "Angaria None", "recover-required": "Angaria Required", "nanomsg": "nanomsg"}
CASES = {"fixed-64": "Fixed 64 B", "mixed-64-to-1024": "Mixed 64–1024 B"}


def measures(report):
    n = report["delivered"]
    out = dict(throughput_per_second=report["pair_delivered_per_second"],
               consumer_completed_per_second=report["consumer_completed_per_second"],
               producer_accepted_per_second=report["producer_accepted_per_second"],
               producer_retries_per_message=report["producer_retries"] / n,
               consumer_empty_polls_per_message=report["consumer_empty_polls"] / n,
               accepted_unobserved_max=report["accepted_unobserved_max"],
               producer_cpu_ns_per_message=report["producer_cpu_ns"] / n,
               consumer_cpu_ns_per_message=report["consumer_cpu_ns"] / n)
    timing = report["per_input"][0]
    for label, distribution in (("actual_delivery", timing["delivery_latency"]),
                                ("actual_ack", timing["completion_latency"]),
                                ("scheduled_delivery", report.get("scheduled_delivery_latency")),
                                ("scheduled_ack", report.get("scheduled_ack_latency")),
                                ("offer_lateness", report.get("offer_lateness"))):
        if distribution:
            for quantile in ("p99", "maximum"):
                key = quantile + "_ns"
                if key in distribution:
                    out[label + "_" + key] = distribution[key]
    return out


def spread(values):
    if not values:
        return None
    return dict(median=median(values), minimum=min(values), maximum=max(values),
                negative=sum(x < 0 for x in values), zero=values.count(0), positive=sum(x > 0 for x in values))


def cell(reports, cohort, percent):
    first = reports[0]["request"]
    interval = first["interval_ns"]
    rounds = sorted({r["request"]["round"] for r in reports})
    study.require(len(rounds) >= 2, "A single round cannot support a performance comparison")
    samples = {(r["request"]["round"], r["request"]["arm"]): measures(r) for r in reports}
    study.require(len(samples) == len(reports) == 2 * len(rounds), "Incomplete or duplicate A/B pair")
    arms = {}
    for arm in "AB":
        observations = [samples[index, arm] for index in rounds]
        arms[arm] = {key: median(sample[key] for sample in observations) for key in observations[0]}
    deltas = {}
    for key in arms["A"]:
        pairs = [(samples[i, "A"][key], samples[i, "B"][key]) for i in rounds]
        absolute = [b-a for a, b in pairs]
        relative = [100*(b-a)/a if a else None for a, b in pairs]
        deltas[key] = dict(absolute=spread(absolute), percent=spread([p for p in relative if p is not None]),
                           absolute_by_round=absolute, percent_by_round=relative)
    return dict(cohort=cohort, case=first["case"], credit=first["credit"], profile=first["profile"],
                rounds=rounds, interval_ns=interval, percent=percent,
                target_offer_per_second=1e9/interval if interval else None, arms=arms, paired=deltas)


def aggregate(root, already_verified):
    rates = {}
    for line in (root / "rates.tsv").read_text().splitlines():
        case, credit, percents, intervals = line.split("\t")
        percent = list(map(int, percents.split()))
        interval = list(map(int, intervals.split()))
        study.require(len(percent) == len(interval), "Calibration length mismatch")
        for p, ns in zip(percent, interval):
            key = case, int(credit), ns
            study.require(key not in rates, "Duplicate calibration")
            rates[key] = p
    source_commit = (root / "source-commit.txt").read_text().strip()
    identity = None
    seen = set()
    cells = []
    for cohort in ("aa", "saturation", *(f"paced-{c}-{k}" for c in CASES for k in (8, 64))):
        d = root / cohort
        manifest = study.read(d / "manifest.json")
        keys = ("version", "binary", "binary_sha256", "worker_source_sha256", "source_commit", "host_label")
        metadata = {key: manifest[key] for key in keys}
        settings = manifest["settings"]
        for key in ("messages", "warmup", "cpu_pair"):
            metadata[key] = settings[key]
        if identity is None:
            identity = metadata
        study.require(identity == metadata and metadata["source_commit"] == source_commit, "Host build or placement differs")
        study.require(manifest["format"] == study.FORMAT and settings["aa"] == (cohort == "aa"), "Wrong cohort format or arms")
        if cohort == "aa":
            cases, credits, intervals, profiles = ["mixed-64-to-1024"], [64], [0], ["recover-none"]
        elif cohort == "saturation":
            cases, credits, intervals, profiles = list(CASES), [8, 64], [0], list(COLORS)
        else:
            case = next(c for c in CASES if cohort.startswith("paced-"+c+"-"))
            credit = int(cohort.rsplit("-", 1)[1])
            cases, credits, profiles = [case], [credit], list(COLORS)
            intervals = [ns for c, k, ns in rates if (c,k) == (case,credit)]
            percentages = sorted(rates[case,credit,ns] for ns in intervals)
            study.require(percentages == [75] or (credit == 64 and percentages == [25,50,75,90]), "Unexpected offered load plan")
        for key, values in (("cases", cases), ("credits", credits), ("intervals_ns", intervals), ("profiles", profiles)):
            study.require(sorted(settings[key]) == sorted(values), "Wrong cohort " + key)
        reports = study.read(d / "summary.json") if already_verified else study.verify(d)
        study.require([r["request"] for r in reports] == study.plan(manifest["settings"]), "Incomplete cohort")
        groups = defaultdict(list)
        for report in reports:
            t = report["request"]
            groups[t["case"], t["credit"], t["interval_ns"], t["profile"]].append(report)
        for (case, credit, ns, profile), group in groups.items():
            key = case, credit, ns
            if ns:
                seen.add(key)
            cells.append(cell(group, cohort, rates[key] if ns else None))
    study.require(set(rates) == seen, "Timing schedule differs from calibration")
    for case, credit, interval in seen:
        medians = [c["arms"][arm]["throughput_per_second"] for c in cells
                   if c["case"] == case and c["credit"] == credit and c["cohort"] == "saturation" for arm in "AB"]
        study.require(len(medians) == 6 and interval == math.ceil(1e11 / (min(medians) * rates[case, credit, interval])),
                      "Absolute offer rate differs from saturation calibration")
    return dict(provenance=identity, cells=cells)


def figures(host, data, output, neo):
    import matplotlib
    matplotlib.use("Agg")
    from matplotlib import pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.ticker import FuncFormatter, LogLocator, NullFormatter

    plt.rcParams.update({"font.family": "DejaVu Sans", "font.size": 10, "axes.spines.top": False,
                         "axes.spines.right": False, "axes.labelcolor": "#293137", "axes.edgecolor": "#808990"})
    legend = [Line2D([], [], color="#30383D", marker="o", markerfacecolor=face, linestyle=style, label=name)
              for face, style, name in (("white", "--", "Legacy"), ("#30383D", "-", "Precomputed"))]
    cells = data["cells"]
    fig, axes = plt.subplots(1, 2, figsize=(9.8, 6.2), sharey=True)
    fig.subplots_adjust(left=.23, right=.98, bottom=.14, top=.81, wspace=.13)
    fig.suptitle(f"{data['provenance']['host_label']}  ·  Saturated delivery", x=.04, ha="left", fontsize=17, fontweight="bold")
    fig.legend(handles=legend, loc="upper left", bbox_to_anchor=(.03,.94), ncol=2, frameon=False)
    labels = []
    positions = []
    for g, (case, credits) in enumerate((case, credits) for case in CASES for credits in (8, 64)):
        for j, profile in enumerate(COLORS):
            c = next(c for c in cells if (c["cohort"], c["case"], c["credit"], c["profile"]) ==
                     ("saturation", case, credits, profile))
            y = g * 4 + j
            labels.append(NAMES[profile])
            positions.append(y)
            for ax, key in zip(axes, ("throughput_per_second", "actual_delivery_p99_ns")):
                a, b = [c["arms"][arm][key]/1000 for arm in "AB"]
                ax.plot([a,b], [y,y], "-", color=COLORS[profile], lw=2)
                ax.scatter(a, y, facecolor="white", edgecolor=COLORS[profile], s=53, zorder=3)
                ax.scatter(b, y, facecolor=COLORS[profile], edgecolor=COLORS[profile], s=20, zorder=4)
        axes[0].text(-.51, g*4-.85, f"{CASES[case]}  ·  {credits} credits",
                     transform=axes[0].get_yaxis_transform(), fontsize=10, weight="bold")
    axes[0].set_yticks(positions, labels)
    axes[0].set_ylim(15, -1.1)
    for ax, name in zip(axes, ("Completed throughput (kmsg/s)", "Actual delivery p99 (µs, log scale)")):
        ax.set_xlabel(name)
        ax.grid(axis="x", alpha=.2)
        ax.set_axisbelow(True)
    axes[0].set_xlim(left=0)
    axes[1].set_xscale("log")
    axes[1].xaxis.set_major_locator(LogLocator(base=10, subs=(1, 2, 5), numticks=12))
    axes[1].xaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v/1000:g}k" if v >= 1000 else f"{v:g}"))
    axes[1].xaxis.set_minor_formatter(NullFormatter())
    fig.text(.04,.025,"Credits apply to Angaria. Throughput counts verified deliveries across the active interval of both workers.",
             fontsize=9, color="#434B51")
    fig.savefig(output / f"saturation-{host}.png", dpi=160)
    plt.close(fig)
    if not neo:
        return
    # Each column has an independent latency scale. All profiles in a panel
    # share the same absolute target rates; nanomsg can set that common ceiling.
    fig, axes = plt.subplots(2, 3, figsize=(10.5, 5.9), sharex="row")
    fig.subplots_adjust(left=.09, right=.98, bottom=.14, top=.80, wspace=.35, hspace=.52)
    fig.suptitle(f"{data['provenance']['host_label']}  ·  Scheduled delivery p99 at 64 credits", x=.03, ha="left",
                 fontsize=16, fontweight="bold")
    fig.legend(handles=legend, loc="upper left", bbox_to_anchor=(.02,.94), ncol=2, frameon=False)
    for i, case in enumerate(CASES):
        for j, profile in enumerate(COLORS):
            ax = axes[i,j]
            rows = sorted((c for c in cells if c["case"] == case and c["credit"] == 64 and
                           c["profile"] == profile and c["interval_ns"]), key=lambda c:c["percent"])
            study.require([c["percent"] for c in rows] == [25, 50, 75, 90], "Full curve requires four calibrated rates")
            x = [c["target_offer_per_second"]/1000 for c in rows]
            for arm, style, face in (("A", "--", "white"), ("B", "-", COLORS[profile])):
                ax.plot(x, [c["arms"][arm]["scheduled_delivery_p99_ns"]/1000 for c in rows], style,
                        marker="o", ms=5, color=COLORS[profile], markerfacecolor=face)
            ax.set_title(NAMES[profile], color=COLORS[profile])
            ax.grid(axis="y", alpha=.25)
            ax.set_yscale("log")
            ax.yaxis.set_major_formatter(FuncFormatter(lambda v, _: f"{v:g}"))
            ax.set_xticks(x, [f"{v:.1f}" for v in x], fontsize=8)
            if j == 0:
                ax.set_ylabel(CASES[case] + "\np99 (µs, log scale)")
    fig.supxlabel("Scheduled offers/s (thousands)", fontsize=11, y=.035)
    fig.savefig(output / f"scheduled-{host}.png", dpi=160)
    plt.close(fig)


def start_wait_summary(root, timings):
    """Check the secondary start-wait experiment against the Mac headline rate."""
    reports = study.verify(root)
    manifest = study.read(root / "manifest.json")
    settings = manifest["settings"]
    study.require(settings.get("compare_start") and settings["rounds"] == 6 and
                  settings["messages"] == 8192 and settings["warmup"] == 512 and
                  settings["cases"] == ["mixed-64-to-1024"] and settings["credits"] == [64]
                  and settings["profiles"] == list(COLORS) and not settings["aa"],
                  "Secondary Mac diagnostic plan differs")
    interval = next(c["interval_ns"] for c in timings["cells"] if c["case"] == "mixed-64-to-1024"
                    and c["credit"] == 64 and c["percent"] == 75)
    study.require(settings["intervals_ns"] == [interval], "Mac diagnostic offer rate differs")
    groups = defaultdict(list)
    for report in reports:
        trial = report["request"]
        done = study.read(study.attempt_dir(root, trial) / "done.json")
        delays = {role + "_start_lateness_ns": result["active_start_ns"] - result["t0_ns"]
                  for role, result in done.items()}
        groups[trial["profile"], trial["start_wait"]].append(dict(measures(report), **delays))
    return dict(source_commit=manifest["source_commit"], interval_ns=interval,
                medians={profile: {wait: {key: median(row[key] for row in groups[profile, wait])
                                          for key in groups[profile, wait][0]} for wait in ("sleep", "spin")}
                         for profile in COLORS})


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host", action="append", nargs=2, required=True, metavar=("LABEL", "TIMINGS"))
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--neo", default="neo", help="Host label for the multi-rate scheduled curve")
    p.add_argument("--verified-summaries", action="store_true", help="Use summaries from an already raw-verified cohort")
    p.add_argument("--mac-start-wait", type=Path, help="Verify the matched Mac start-wait diagnostic")
    args = p.parse_args()
    args.output.mkdir(parents=True, exist_ok=True)
    hosts = {}
    for label, root in args.host:
        study.require(label not in hosts and re.fullmatch(r"[A-Za-z0-9_-]+", label), "Invalid/duplicate host label")
        hosts[label] = aggregate(Path(root), args.verified_summaries)
        figures(label, hosts[label], args.output, label == args.neo)
    summary = dict(format="angaria-overhead-aggregate-v1", hosts=hosts)
    if args.mac_start_wait:
        summary["mac_start_wait"] = start_wait_summary(args.mac_start_wait, hosts["mac"])
    study.loss.write_json(args.output / "aggregate.json", summary)


if __name__ == "__main__":
    main()
