"""Summarize alternating build comparisons and plot completed throughput and offer-to-ACK p99."""
import argparse
from collections import defaultdict
import json
from pathlib import Path
from statistics import median

import matplotlib
matplotlib.use("Agg")
from matplotlib import pyplot as plt
from matplotlib.lines import Line2D

ARMS = ("baseline", "candidate")
CASES = ("fixed-saturated", "mixed-saturated", "fixed-paced", "mixed-paced", "none-control", "aa-control")
LABELS = ("64 B · saturated", "Mixed · saturated", "64 B · paced", "Mixed · paced")


def aggregate(root):
    reports = json.loads((root / "summary.json").read_text())
    pairs = defaultdict(lambda: defaultdict(dict))
    for row in reports:
        r = row["request"]
        if r["cohort"] == "aa":
            case = "aa-control"
        elif r["profile"] == "recover-none":
            case = "none-control"
        else:
            case = ("fixed" if r["case"] == "fixed-64" else "mixed") + ("-paced" if r["interval_ns"] else "-saturated")
        data = row["per_input"][0]
        metrics = dict(completed_per_s=row["pair_delivered_per_second"],
                       delivery_p99_us=data["delivery_latency"]["p99_ns"] / 1000,
                       consumer_cpu_ns=row["consumer_cpu_ns"] / row["delivered"],
                       producer_retries_per_msg=row["producer_retries"] / row["delivered"])
        if data["completion_latency"]:
            metrics["ack_p99_us"] = data["completion_latency"]["p99_ns"] / 1000
        if r["interval_ns"]:
            for name in ("scheduled_delivery_latency", "scheduled_ack_latency", "offer_lateness"):
                metrics[name + "_p99_us"] = row[name]["p99_ns"] / 1000
        pair = pairs[case][r["round"]]
        if r["arm"] in pair:
            raise ValueError("Duplicated arm within round")
        pair[r["arm"]] = metrics
    if set(pairs) != set(CASES):
        raise ValueError("Unexpected workload population")
    cells = {}
    for case in CASES:
        rounds = pairs[case]
        if set(rounds) != set(range(1, 7)) or any(set(p) != set(ARMS) for p in rounds.values()):
            raise ValueError("Missing paired observations")
        cell = {}
        for key in rounds[1]["baseline"]:
            a, b = ([rounds[i][arm][key] for i in sorted(rounds)] for arm in ARMS)
            deltas = [(y/x - 1) * 100 if x else None for x, y in zip(a, b)]
            pct = [n for n in deltas if n is not None]
            cell[key] = dict(baseline=median(a), candidate=median(b),
                             median_paired_pct=median(pct) if pct else None,
                             paired_pct=deltas, baseline_rounds=a, candidate_rounds=b)
        cells[case] = cell
    return cells


def plot(hosts, target):
    plt.rcParams.update({"font.size": 9, "axes.spines.top": False, "axes.spines.right": False,
                         "axes.spines.left": False})
    fig, axes = plt.subplots(2, 3, figsize=(11, 5.95), sharey=True)
    fig.subplots_adjust(top=.79, bottom=.15, left=.16, right=.98, wspace=.17, hspace=.45)
    color = "#176DB2"
    for row, (host, cells) in enumerate(hosts.items()):
        for col, (key, unit, scale) in enumerate((("completed_per_s", "Completed throughput (kmsg/s)", 1000),
                    ("ack_p99_us", "Actual offer to ACK p99 (µs)", 1),
                    ("scheduled_ack_latency_p99_us", "Scheduled offer to ACK p99 (µs)", 1))):
            ax = axes[row, col]
            for i, case in enumerate(CASES[:4]):
                y = 3-i
                m = cells[case].get(key)
                if m is None:
                    continue
                a, b = (m[arm]/scale for arm in ARMS)
                ax.plot([a,b],[y,y],color=color,linewidth=2)
                ax.scatter(a,y,s=76,edgecolor=color,facecolor="white",linewidth=1.5,zorder=3)
                ax.scatter(b,y,s=27,color=color,zorder=4)
            ax.set_yticks([3,2,1,0], LABELS)
            ax.set_ylim(-.5,3.5)
            maximum = max(max(cells[case][key][arm] for arm in ARMS) / scale
                          for case in CASES[:4] if key in cells[case])
            ax.set_xlim(0, 1.10 * maximum)
            ax.grid(axis="x",alpha=.2)
            ax.set_axisbelow(True)
            ax.tick_params(axis="y",length=0)
            if row == 0:
                ax.set_title(unit, fontweight="bold", fontsize=10)
        fig.text(.025, axes[row,0].get_position().y1 + .026, host, fontweight="bold", fontsize=12)
    fig.suptitle("Required messages from offer through acknowledgment",x=.025,y=.98,
                 ha="left",fontsize=16,fontweight="bold")
    fig.legend(handles=[Line2D([],[],ls="",marker="o",color=color,markerfacecolor=face,label=name)
                for name, face in (("Stock","white"),("Native-width encoding",color))],
               ncol=2,loc="upper left",bbox_to_anchor=(.018,.935),frameon=False)
    fig.text(.025,.028,"Points show medians of six runs per build. Saturated trials have no scheduled offer time. Mixed payloads cycle through 64, 129, 511 and 1,024 bytes.")
    fig.savefig(target, dpi=160)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--host", nargs=2, action="append", required=True, metavar=("LABEL","RAW"))
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    hosts = {label: aggregate(Path(path)) for label, path in args.host}
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output/"transport-results.json").write_text(json.dumps(hosts, indent=2, sort_keys=True)+"\n")
    plot(hosts, args.output/"transport.png")
