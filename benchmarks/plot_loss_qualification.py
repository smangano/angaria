#!/usr/bin/env python3
"""Reconstruct retained raw attempts before producing step-5.6 figures."""

import argparse
import csv
import hashlib
import json
from pathlib import Path
import statistics
import tarfile

import loss_study as study


def read_group(directory):
    """Aggregate independently verified rotations, never pooled message tails."""
    group_file = directory / "COHORTS.json"
    if group_file.exists():
        group = json.loads(group_file.read_text())
        members = group["members"]
    else:
        members = [dict(path=directory.name)]
    manifests, reports, provenance = [], [], []
    for member in members:
        if member["path"] != Path(member["path"]).name:
            raise RuntimeError("Cohort member must be a direct sibling directory")
        source = directory.parent / member["path"]
        manifest_bytes = (source / "manifest.json").read_bytes()
        digest = hashlib.sha256(manifest_bytes).hexdigest()
        if "manifest_sha256" in member and digest != member["manifest_sha256"]:
            raise RuntimeError("Cohort manifest changed: " + str(source))
        manifest, population = study.reconstruct(source)
        # Keep the original frozen reports byte-for-byte. This additional
        # metric removes planned-start wakeup lateness without discarding
        # producer activity that preceded consumer activation/buffer draining.
        for request, report in zip(manifest["attempts"], population):
            with tarfile.open(source / f"raw/attempt-{request['attempt']:04d}.tar.gz") as archive:
                done = json.load(archive.extractfile("done.json"))
            earliest = min(done[role]["active_start_ns"] for role in ["producer", "consumer"])
            pair_ns = done["consumer"]["end_ns"] - earliest
            if pair_ns <= 0:
                raise RuntimeError("Invalid actual-activity completion interval")
            report["pair_delivered_per_second"] = report["delivered"] * 1e9 / pair_ns
            report["actor_start_skew_ns"] = done["consumer"]["active_start_ns"] - done["producer"]["active_start_ns"]
        manifests.append(manifest)
        reports.extend(population)
        provenance.append(dict(path=member["path"], manifest_sha256=digest, attempts=len(population),
                               source=manifest["source"], build=manifest["build"], cpu_pair=manifest["cpu_pair"]))
    first = manifests[0]
    for manifest in manifests[1:]:
        if (manifest["source"] != first["source"] or manifest["cases"] != first["cases"] or
                manifest["host_label"] != first["host_label"] or manifest["cpu_pair"] != first["cpu_pair"] or
                manifest["build"]["sha256"] != first["build"]["sha256"] or
                set(manifest["plan_options"]["profiles"]) != set(first["plan_options"]["profiles"])):
            raise RuntimeError("Incompatible source or case population in a cohort group")
    return first, reports, provenance


def median(values):
    return statistics.median(values)


def draw(output, summaries):
    # Set MPLCONFIGDIR to a writable directory when invoking this tool.
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt
    import numpy as np

    plt.rcParams.update({"font.size": 10, "axes.spines.top": False, "axes.spines.right": False,
                         "svg.fonttype": "none", "savefig.facecolor": "white"})
    colors = ["#25547a", "#5b88ae", "#ce7b26", "#e6b36f", "#737e80"]
    profiles = ["recover-none", "recover-required", "loss-none", "loss-required", "nanomsg"]
    labels = ["Recorded\nNone", "Recorded\nRequired", "AllowLoss\nNone", "AllowLoss\nRequired", "nanomsg"]
    rows = {(phase, host, side): { (row["case"], row["profile"]): row for row in summary["rows"] }
            for (phase, host, side), summary in summaries.items()}

    def save(fig, name):
        fig.savefig(output / (name + ".png"), dpi=160)
        svg = output / (name + ".svg")
        fig.savefig(svg)
        svg.write_text("\n".join(line.rstrip() for line in svg.read_text().splitlines()) + "\n")
        plt.close(fig)

    fig, axes = plt.subplots(2, 2, figsize=(12, 8), constrained_layout=True)
    for col, host in enumerate(["neo", "mac"]):
        for line, mode in enumerate(["none", "required"]):
            ax = axes[line, col]
            x = np.arange(2)
            for offset, phase, color in [(-0.19, "initial", "#b6c5cf"), (0.19, "final", "#25547a")]:
                metrics = [rows[phase, host, "candidate"][f"shared-n{n}-p64-k64-delay50", "loss-" + mode]
                           ["consumer_active_ns"] for n in [1, 2]]
                values = [metric["median"] / 1e6 for metric in metrics]
                error = [[(metric["median"] - metric["minimum"]) / 1e6 for metric in metrics],
                         [(metric["maximum"] - metric["median"]) / 1e6 for metric in metrics]]
                bars = ax.bar(x + offset, values, 0.36, yerr=error, capsize=3, label=phase, color=color)
                ax.bar_label(bars, labels=[f"{value:.2f}" for value in values], padding=4, fontsize=9)
            ax.set_xticks(x, ["1 input: 64 delivered", "2 inputs: 128 delivered"])
            ax.set_title(("neo Linux ARM64" if host == "neo" else "Local Mac ARM64") + " · " + mode)
            ax.set_ylabel("Active catch-up time (ms; lower is better)")
            ax.grid(axis="y", alpha=0.2)
            ax.set_axisbelow(True)
            ax.margins(y=0.25)
            ax.legend(frameon=False)
    fig.suptitle("Refinements reduce warm-Source catch-up time\n"
                 "50 ms consumer pause; 4,096 accepted/input; newest 64/input delivered, 4,032/input explicitly skipped\n"
                 "Bars: median of 3 runs; whiskers: observed range. Source already open; interval begins after the pause.",
                 fontsize=12)
    save(fig, "catch-up-tuning")

    for host in ["neo", "mac"]:
        fig, axes = plt.subplots(2, 2, figsize=(13, 8), constrained_layout=True)
        for col, count in enumerate([1, 2]):
            case = f"shared-n{count}-p64-k64-delay0"
            selected = [rows["final", host, "candidate"][case, profile] for profile in profiles]
            x = np.arange(len(profiles))
            ax = axes[0, col]
            metric = [row["pair_delivered_per_second"] for row in selected]
            values = [item["median"] / 1e6 for item in metric]
            error = [[(item["median"] - item["minimum"]) / 1e6 for item in metric],
                     [(item["maximum"] - item["median"]) / 1e6 for item in metric]]
            ax.bar(x, values, color=colors, yerr=error, capsize=3)
            for index, row in enumerate(selected):
                if profiles[index].startswith("loss-"):
                    ax.text(index, values[index], f"{row['delivered']['median']:g}/{4096 * count}\ndelivered",
                            ha="center", va="bottom", fontsize=8)
            ax.set_xticks(x, labels)
            ax.set_title(f"{count} input{'s' if count > 1 else ''} · unpaced live burst")
            ax.set_ylabel("Delivered throughput (million/s)")
            ax.grid(axis="y", alpha=0.2)
            ax.set_axisbelow(True)
            ax.margins(y=0.3)
            ax = axes[1, col]
            for input_id in range(count):
                offset = 0 if count == 1 else (-0.1 if input_id == 0 else 0.1)
                metric = [row["per_input"][input_id]["p50_ns"] for row in selected]
                centers = [median(value) / 1000 for value in metric]
                error = [[(median(value) - min(value)) / 1000 for value in metric],
                         [(max(value) - median(value)) / 1000 for value in metric]]
                ax.errorbar(x + offset, centers, yerr=error, fmt="o" if input_id == 0 else "s",
                            color="#25547a" if input_id == 0 else "#ce7b26", capsize=3,
                            label=f"Input {input_id + 1}")
            ax.set_yscale("log")
            ax.set_xticks(x, labels)
            ax.set_ylabel("Per-input delivery p50 (µs; log scale)")
            ax.grid(axis="y", alpha=0.2)
            ax.legend(frameon=False)
        fig.suptitle(("neo Linux ARM64" if host == "neo" else "Local Mac ARM64") +
                     " · final recorded delivery and nanomsg control\n"
                     "64-byte payload; K=64; 4,096 accepted/input; 3 runs per cell. Gaps are never counted as delivered.\n"
                     "Rate: first actual actor activity to consumer completion; nanomsg has no recording/ACK and different buffering.",
                     fontsize=12)
        save(fig, host + "-latency-throughput")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("data_root", type=Path, help="Restored original cohort root, including raw attempt archives")
    parser.add_argument("output", type=Path)
    parser.add_argument("--initial-directory", default=".", help="Directory containing initial cohort groups")
    parser.add_argument("--final-directory", default="final", help="Sibling directory containing final cohort groups")
    args = parser.parse_args()
    output = args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    summaries, provenance = {}, []
    for phase in ["initial", "final"]:
        root = args.data_root / (args.initial_directory if phase == "initial" else args.final_directory)
        for host in ["mac", "neo"]:
            for side, suffix in [("control", "control"), ("candidate", "loss")]:
                manifest, reports, sources = read_group(root / (host + "-" + suffix))
                key = phase, host, side
                summary = study.summarize(output, manifest, reports)
                for row in summary["rows"]:
                    population = [report for report in reports if report["request"]["case"] == row["case"] and
                                  report["request"]["profile"] == row["profile"]]
                    for metric in ["pair_delivered_per_second", "actor_start_skew_ns"]:
                        values = [report[metric] for report in population]
                        row[metric] = dict(median=median(values), minimum=min(values), maximum=max(values), values=values)
                # summarize creates a derived file only in the output directory.
                summaries[key] = summary
                provenance.append(dict(phase=phase, host=host, side=side, attempts=len(reports), cohorts=sources))
    (output / "summary.json").unlink()
    # Keep exact provenance once per distinct object rather than repeating the
    # same source hash inventory for every host, rotation and derived table.
    inventories = {"sources": {}, "builds": {}}
    def intern(kind, value):
        digest = hashlib.sha256(json.dumps(value, sort_keys=True).encode()).hexdigest()
        inventories[kind][digest] = value
        return digest
    for entry in provenance:
        for cohort in entry["cohorts"]:
            cohort["source_id"] = intern("sources", cohort.pop("source"))
            cohort["build_id"] = intern("builds", cohort.pop("build"))
    for summary in summaries.values():
        summary["source_id"] = intern("sources", summary.pop("source"))
    payload = {"/".join(key): value for key, value in summaries.items()}
    (output / "measurements.json").write_text(json.dumps(payload, indent=2, sort_keys=True) + "\n")
    (output / "provenance.json").write_text(json.dumps(dict(cohorts=provenance, **inventories), indent=2, sort_keys=True) + "\n")
    with (output / "comparison.csv").open("w", newline="") as stream:
        writer = csv.writer(stream, lineterminator="\n")
        writer.writerow(["phase", "host", "revision", "profile", "case", "attempts", "delivered_median",
                         "lost_median", "pair_delivered_per_second", "active_delivered_per_second", "active_interval_ms", "input", "delivery_p50_us",
                         "delivery_p99_us_if_supported", "delivery_p99_supported_runs"])
        for (phase, host, side), summary in summaries.items():
            for row in summary["rows"]:
                for item in row["per_input"]:
                    writer.writerow([phase, host, side, row["profile"], row["case"], row["attempts"],
                                     row["delivered"]["median"], row["lost"]["median"],
                                     row["pair_delivered_per_second"]["median"],
                                     row["active_delivered_per_second"]["median"], row["consumer_active_ns"]["median"] / 1e6,
                                     item["input"], median(item["p50_ns"]) / 1000,
                                     median(item["p99_ns"]) / 1000 if item["p99_ns"] else "",
                                     len(item["p99_ns"])])
    draw(output, summaries)
    print("Reconstructed all raw populations and generated loss qualification figures.")


if __name__ == "__main__":
    main()
