#!/usr/bin/env python3
"""Rebuild the receipt-page timing aggregate and figures from original attempt directories."""
import argparse
from collections import defaultdict
from pathlib import Path
import re
from statistics import median
import sys

sys.dont_write_bytecode = True
import paired

ARMS = ("baseline", "candidate")
PHASES = ("first_half", "second_half", "beyond_cap")
NAMES = {"fixed-64": "64 B", "mixed-64-to-1024": "Mixed"}
COLORS = {"recover-none": "#15735E", "recover-required": "#176DB2"}


def distribution(result, prefix, values):
    """Copy available quantiles. A small eligible population never produces a p99 claim."""
    if values:
        for key in ("count","p50_ns","p99_ns","maximum_ns"):
            if key in values:
                result[prefix+"_"+key] = values[key]


def attempt_metrics(root, report):
    req = report["request"]
    rows = report["per_input"][0]
    n = report["delivered"]
    result = dict(pair_throughput_per_second=report["pair_delivered_per_second"],
                  consumer_completed_per_second=report["consumer_completed_per_second"],
                  producer_cpu_ns_per_message=report["producer_cpu_ns"]/n,
                  consumer_cpu_ns_per_message=report["consumer_cpu_ns"]/n,
                  producer_retries_per_message=report["producer_retries"]/n,
                  consumer_empty_polls_per_message=report["consumer_empty_polls"]/n,
                  accepted_unobserved_max=report["accepted_unobserved_max"], **report["setup"])
    for name,value in (("actual_delivery",rows["delivery_latency"]),("actual_ack",rows["completion_latency"]),
                       ("scheduled_delivery",report.get("scheduled_delivery_latency")),
                       ("scheduled_ack",report.get("scheduled_ack_latency")),
                       ("offer_lateness",report.get("offer_lateness"))):
        distribution(result,name,value)
    for phase,w in report["receipt_windows"].items():
        for key in ("actual_delivery","actual_ack","scheduled_delivery","scheduled_ack","offer_lateness"):
            distribution(result,phase+"."+key,w.get(key))
    if req["profile"] != "recover-required":
        return result
    directory = paired.overhead.attempt_dir(root,req)
    received = paired.loss.raw_rows(directory / "consumer.bin")
    accepted = paired.loss.raw_rows(directory / "producer.bin")
    all_ready = []
    for phase,w in report["receipt_windows"].items():
        samples = []
        # Use two consecutive measured messages in the same phase. A send
        # return strictly before the prior ACK stamp proves availability even on coarse clocks.
        # This interval includes any work between calls and scheduling delays.
        for i in range(w["first_sequence"],w["last_sequence"]):
            prev_ack = received[i-1][6]
            if accepted[i][5] < prev_ack:
                samples.append(received[i][5] - prev_ack)
        result[phase+".ready_turnaround_count"] = len(samples)
        if samples:
            distribution(result,phase+".ready_turnaround",paired.loss.loss_quantiles(samples))
        all_ready.extend(samples)
    result["ready_turnaround_count"] = len(all_ready)
    if all_ready:
        distribution(result,"ready_turnaround",paired.loss.loss_quantiles(all_ready))
    return result


def paired_metric(samples, key, rounds):
    series = {arm:[samples[r,arm].get(key) for r in rounds] for arm in ARMS}
    a, b = (series[arm] for arm in ARMS)
    differences = [y-x if x is not None and y is not None else None for x,y in zip(a,b)]
    percents = [100*d/x if d is not None and x else None for x,d in zip(a,differences)]
    valid = [d for d in differences if d is not None]
    relative = [v for v in percents if v is not None]
    return dict(median={arm:median(v for v in data if v is not None) if any(v is not None for v in data) else None
                        for arm,data in series.items()}, by_round=series, delta_by_round=differences,
                median_delta=median(valid) if valid else None, percent_by_round=percents,
                median_percent=median(relative) if relative else None,
                percent_range=[min(relative),max(relative)] if relative else None,
                signs=dict(negative=sum(d<0 for d in valid),zero=valid.count(0),positive=sum(d>0 for d in valid)))


def aggregate(root):
    paired.verify(root)
    manifest = paired.read(root/"manifest.json")
    s = manifest["settings"]
    paired.require(s["rounds"] == 4 and s["messages"] == 32768 and s["warmup"] == 512,
                   "Headline figures require the planned four pairs, 32768 messages and 512 warmup")
    grouped = defaultdict(dict)
    for report in paired.read(root/"summary.json"):
        t = report["request"]
        grouped[t["case"], t["profile"], t["interval_ns"]][t["round"],t["arm"]] = attempt_metrics(root,report)
    cells = []
    for (case,profile,interval),samples in sorted(grouped.items()):
        rounds = list(range(1,s["rounds"]+1))
        paired.require(len(samples)==2*len(rounds),"Incomplete paired cell")
        metrics = sorted(set().union(*(d.keys() for d in samples.values())))
        cells.append(dict(case=case,profile=profile,interval_ns=interval,
                          target_offers_per_second=1e9/interval if interval else None,
                          rounds=rounds,metrics={k:paired_metric(samples,k,rounds) for k in metrics}))
    return dict(host_label=manifest["host_label"],system=manifest["system"],settings=s,
                binary_sha256={arm:manifest["builds"][arm]["binary_sha256"] for arm in ARMS}, cells=cells)


def figures(host, data, output):
    import matplotlib
    matplotlib.use("Agg")
    from matplotlib import pyplot as plt
    from matplotlib.lines import Line2D
    from matplotlib.ticker import FuncFormatter
    plt.rcParams.update({"font.family":"DejaVu Sans","font.size":10,"axes.spines.top":False,
                         "axes.spines.right":False,"axes.edgecolor":"#889198","text.color":"#263139"})
    legend = [Line2D([],[],color="#34414A",marker="o",lw=0,markerfacecolor=face,label=label)
              for face,label in (("white","Baseline"),("#34414A","1 MiB candidate"))]

    def draw(ax,y,cell,key,divisor):
        metric = cell["metrics"].get(key,{})
        values = metric.get("median",{})
        complete = all(all(x is not None for x in metric.get("by_round",{}).get(k,[])) for k in ARMS)
        if not complete or not all(values.get(k) is not None for k in ARMS):
            ax.text(.02,y,"—",transform=ax.get_yaxis_transform(),va="center",color="#899197")
            return
        a,b = (values[k]/divisor for k in ARMS)
        color = COLORS[cell["profile"]]
        ax.plot([a,b],[y,y],color=color,lw=2)
        ax.scatter(a,y,facecolor="white",edgecolor=color,s=60,zorder=3)
        ax.scatter(b,y,facecolor=color,edgecolor=color,s=22,zorder=4)

    def page(title, figsize, columns):
        fig,axes=plt.subplots(1,columns,figsize=figsize,sharey=True)
        fig.suptitle(data["host_label"]+"  ·  "+title,x=.025,y=.98,ha="left",fontsize=15,fontweight="bold")
        fig.legend(handles=legend,ncol=2,frameon=False,loc="upper left",bbox_to_anchor=(.016,.92))
        return fig,axes

    def axis(ax, label, log=False):
        ax.set_xlabel(label)
        ax.grid(axis="x",alpha=.22)
        ax.set_axisbelow(True)
        if log:
            from matplotlib.ticker import LogLocator, NullFormatter
            ax.set_xscale("log")
            ax.xaxis.set_major_locator(LogLocator(base=10,subs=(1,2,5),numticks=10))
            ax.xaxis.set_major_formatter(FuncFormatter(lambda n,_:f"{n/1000:g}k" if n>=1000 else f"{n:g}"))
            ax.xaxis.set_minor_formatter(NullFormatter())
        else:
            ax.set_xlim(0, ax.get_xlim()[1]*1.06)

    cells = sorted(data["cells"],key=lambda c:(c["profile"]=="recover-none",c["interval_ns"]>0,c["case"]))
    fig,axes=page("Receipt preparation and delivery",(10.0,4.35),3)
    fig.subplots_adjust(left=.246,right=.975,bottom=.23,top=.73,wspace=.22)
    for y,c in enumerate(cells):
        draw(axes[0],y,c,"pair_throughput_per_second",1000)
        draw(axes[1],y,c,"actual_delivery_p99_ns",1000)
        draw(axes[2],y,c,"scheduled_delivery_p99_ns",1000)
    labels=[f"{NAMES[c['case']]}  ·  "+("Required" if c["profile"]=="recover-required" else "None")
            +"  ·  "+("paced" if c["interval_ns"] else "saturated") for c in cells]
    axes[0].set_yticks(range(len(cells)),labels)
    axes[0].set_ylim(len(cells)-.55,-.45)
    axis(axes[0],"Completed throughput\n(kmsg/s)")
    axis(axes[1],"Actual delivery p99\n(µs, log scale)",True)
    axis(axes[2],"Scheduled delivery p99\n(µs)")
    from matplotlib.ticker import MaxNLocator
    axes[2].xaxis.set_major_locator(MaxNLocator(nbins=4,min_n_ticks=3))
    fig.text(.025,.033,"Points show the median of four attempts per arm. Saturated trials have no scheduled offer time.",fontsize=9)
    fig.savefig(output/f"timing-{host}.png",dpi=160)
    plt.close(fig)

    fig,axes=page("Required delivery by receipt sequence",(10.2,6),2)
    fig.subplots_adjust(left=.20,right=.975,bottom=.17,top=.82,wspace=.19)
    ys=[]
    labels=[]
    for group,c in enumerate(c for c in cells if c["profile"]=="recover-required"):
        for i,phase in enumerate(PHASES):
            y=group*4+i
            ys.append(y)
            labels.append(("513–8,192","8,193–16,384","16,385–33,280")[i])
            draw(axes[0],y,c,phase+".actual_delivery_p99_ns",1000)
            draw(axes[1],y,c,phase+".ready_turnaround_p99_ns",1000)
        axes[0].text(-.43,group*4-.72,NAMES[c["case"]]+(" · paced" if c["interval_ns"] else " · saturated"),
                     transform=axes[0].get_yaxis_transform(),fontsize=10,fontweight="bold")
    axes[0].set_yticks(ys,labels)
    axes[0].set_ylim(14.65,-.98)
    axis(axes[0],"Actual delivery p99 (µs, log scale)",True)
    axis(axes[1],"Prior ACK to next delivery p99 (µs)",False)
    fig.text(.025,.035,"Right panel requires a send return before the prior ACK and ≥1,000 eligible intervals per attempt.\n"
             "The 1 MiB preparation ends after receipt 16,384. A page may straddle the byte boundary.",fontsize=9)
    fig.savefig(output/f"windows-{host}.png",dpi=160)
    plt.close(fig)


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host",nargs=2,action="append",required=True,metavar=("LABEL","TIMINGS"))
    p.add_argument("--output",type=Path,required=True)
    args=p.parse_args()
    args.output.mkdir(parents=True,exist_ok=True)
    hosts={}
    for label, directory in args.host:
        paired.require(label not in hosts and re.fullmatch(r"[A-Za-z0-9_-]+",label),"Invalid/duplicate host label")
        hosts[label]=aggregate(Path(directory))
        figures(label,hosts[label],args.output)
    paired.write(args.output/"aggregate.json",dict(format="angaria-receipt-page-timing-v1",hosts=hosts,
                 definitions=dict(arm_median="Median of available independent attempt metrics, never pooled messages.",
                 percent="100 * (candidate - baseline) / baseline, paired by round; null when missing or zero baseline.",
                 ready_turnaround="Current delivery observation minus prior ACK return; send return must be strictly earlier "
                                  "than prior ACK (equal ticks excluded) and both deliveries must be in the same measured sequence window.",
                 ready_p99="At least 1,000 eligible intervals in a given attempt and window.",
                 pair_throughput="Verified completed messages / elapsed time from first active actor to last actor end.")))


if __name__ == "__main__":
    main()
