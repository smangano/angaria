#!/usr/bin/env python3
"""Reconstruct complete matched-input raw cohorts and plot run-level results."""

import argparse
import csv
import json
from pathlib import Path
import statistics

import matched_input_study as study


PROFILES = ("recover-none", "recover-required", "nanomsg")
LABELS = ("Angaria\nNone", "Angaria\nRequired", "nanomsg")


def distribution(values):
    return dict(median=statistics.median(values), minimum=min(values), maximum=max(values), values=values)


def aggregate(manifest, reports):
    rows = []
    for case, configuration in manifest["cases"].items():
        for profile in PROFILES:
            population = [r for r in reports if r["request"]["case"] == case and r["request"]["profile"] == profile]
            if not population:
                raise RuntimeError("Missing profile in matched cohort")
            row = dict(case=case, inputs=configuration["inputs"], profile=profile, attempts=len(population), per_input=[])
            for metric in ("pair_delivered_per_second", "pair_interval_ns", "consumer_completed_per_second",
                           "actor_start_skew_ns", "producer_cpu_ns", "consumer_cpu_ns", "delivered"):
                row[metric] = distribution([r[metric] for r in population])
            for input_id in range(configuration["inputs"]):
                values = [r["per_input"][input_id] for r in population]
                selected = dict(input=input_id, samples=[r["delivered"] for r in values])
                for kind in ("delivery_latency", "completion_latency"):
                    selected[kind] = {metric: distribution([r[kind][metric] for r in values])
                                      for metric in ("p50_ns", "p99_ns")} if values[0][kind] else None
                row["per_input"].append(selected)
            rows.append(row)
    return rows


def draw(output, populations):
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np

    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False,
                         "svg.fonttype": "none", "savefig.facecolor": "white"})
    for host, rows in populations.items():
        table = {(r["inputs"], r["profile"]): r for r in rows}
        fig, axes = plt.subplots(3, 2, figsize=(12, 11), constrained_layout=True, sharey="row")
        for column, count in enumerate((1, 2)):
            selected = [table[count, profile] for profile in PROFILES]
            x = np.arange(len(PROFILES))
            ax = axes[0, column]
            metrics = [r["pair_delivered_per_second"] for r in selected]
            centers = [m["median"] / 1e6 for m in metrics]
            error = [[(m["median"] - m["minimum"]) / 1e6 for m in metrics],
                     [(m["maximum"] - m["median"]) / 1e6 for m in metrics]]
            bars = ax.bar(x, centers, yerr=error, capsize=3, color=["#25547a", "#5b88ae", "#737e80"])
            ax.bar_label(bars, labels=[f"{v:.3f}" for v in centers], padding=5)
            for index, metric in enumerate(metrics):
                ax.scatter(index + np.linspace(-0.09, 0.09, len(metric["values"])),
                           [v / 1e6 for v in metric["values"]], s=12, color="#172630", alpha=0.6)
            ax.set_title(f"{count} real input{'s' if count > 1 else ''}")
            ax.set_ylabel("Completed messages (million/s)")
            ax.margins(y=0.25)
            for line, quantile in ((1, "p50_ns"), (2, "p99_ns")):
                ax = axes[line, column]
                for input_id in range(count):
                    offset = 0 if count == 1 else (-0.12 if input_id == 0 else 0.12)
                    metrics = [r["per_input"][input_id]["delivery_latency"][quantile] for r in selected]
                    centers = [m["median"] / 1000 for m in metrics]
                    error = [[(m["median"] - m["minimum"]) / 1000 for m in metrics],
                             [(m["maximum"] - m["median"]) / 1000 for m in metrics]]
                    ax.errorbar(x + offset, centers, yerr=error, fmt="o" if input_id == 0 else "s",
                                capsize=3, color="#25547a" if input_id == 0 else "#ce7b26", label=f"Input {input_id + 1}")
                    for index, metric in enumerate(metrics):
                        ax.scatter(index + offset + np.linspace(-0.035, 0.035, len(metric["values"])),
                                   [v / 1000 for v in metric["values"]], s=9,
                                   color="#25547a" if input_id == 0 else "#ce7b26", alpha=0.4)
                ax.set_yscale("log")
                ax.set_ylabel("Delivery " + quantile.removesuffix("_ns") + " (µs; log scale)")
                ax.legend(frameon=False)
        for ax in axes.flat:
            ax.set_xticks(range(len(PROFILES)), LABELS)
            ax.grid(axis="y", alpha=0.2)
            ax.set_axisbelow(True)
        fig.suptitle(("neo Linux ARM64" if host == "neo" else "Local Mac ARM64") +
                     " · fixed-total input comparison\n"
                     "1,048,576 verified messages; 8,192 warmup; 64-byte payload; six runs/profile/input count.\n"
                     "One producer process → one consumer; shared Angaria log; nanomsg has one IPC connection per input.\n"
                     "Medians with all run values and observed ranges.\n"
                     "Angaria records messages; Required also ACKs. Buffer settings and semantics differ.", fontsize=12)
        fig.savefig(output / (host + "-latency-throughput.png"), dpi=160)
        svg = output / (host + "-latency-throughput.svg")
        fig.savefig(svg)
        svg.write_text("\n".join(line.rstrip() for line in svg.read_text().splitlines()) + "\n")
        plt.close(fig)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data_root", type=Path, help="Restored raw root with mac/ and neo/ cohorts")
    parser.add_argument("output", type=Path)
    parser.add_argument("--hosts", nargs="+", choices=("mac", "neo"), default=["mac", "neo"],
                        help="Verify and render one finished host independently, or both by default")
    options = parser.parse_args()
    options.output.mkdir(parents=True, exist_ok=True)
    populations, provenance, snapshots = {}, {}, []
    if len(set(options.hosts)) != len(options.hosts):
        raise RuntimeError("Choose each host at most once")
    for host in options.hosts:
        directory = options.data_root / host
        manifest, reports = study.reconstruct(directory)
        for configuration in manifest["cases"].values():
            if (configuration["messages"] * configuration["inputs"] != 1048576 or
                    configuration["warmup"] * configuration["inputs"] != 8192 or
                    configuration["nanomsg_topology"] != "separate"):
                raise RuntimeError("Unexpected fixed-total or connection topology")
        snapshots.append(manifest["source"])
        rows = aggregate(manifest, reports)
        if len(rows) != 6 or any(r["attempts"] != 6 or r["delivered"]["values"] != [1048576] * 6 for r in rows):
            raise RuntimeError("Incomplete six-rotation matched population")
        populations[host] = rows
        provenance[host] = {key: manifest[key] for key in ("source", "build", "host_label", "cpu_pair", "plan_options")}
        provenance[host]["manifest_sha256"] = study.sha256(directory / "manifest.json")
        provenance[host]["verified_attempts"] = len(reports)
        provenance[host]["renderer"] = dict(path="benchmarks/plot_matched_inputs.py", sha256=study.sha256(Path(__file__)))
    if len(snapshots) == 2 and snapshots[0] != snapshots[1]:
        raise RuntimeError("Mac and Linux did not measure the same frozen source")
    (options.output / "measurements.json").write_text(json.dumps(populations, indent=2, sort_keys=True) + "\n")
    (options.output / "provenance.json").write_text(json.dumps(provenance, indent=2, sort_keys=True) + "\n")
    with (options.output / "comparison.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(("host", "inputs", "profile", "runs", "completed_per_second", "minimum", "maximum",
                         "input", "delivery_p50_us", "delivery_p99_us", "completion_p50_us", "completion_p99_us"))
        for host, rows in populations.items():
            for row in rows:
                rate = row["pair_delivered_per_second"]
                for item in row["per_input"]:
                    delivery, completion = item["delivery_latency"], item["completion_latency"]
                    writer.writerow((host, row["inputs"], row["profile"], row["attempts"], rate["median"],
                                     rate["minimum"], rate["maximum"], item["input"],
                                     delivery["p50_ns"]["median"] / 1000, delivery["p99_ns"]["median"] / 1000,
                                     completion["p50_ns"]["median"] / 1000 if completion else "",
                                     completion["p99_ns"]["median"] / 1000 if completion else ""))
    draw(options.output, populations)
    print(f"Verified {len(options.hosts)} original raw cohort(s) and rendered matched latency/throughput figures.")


if __name__ == "__main__":
    main()
