#!/usr/bin/env python3
"""Strict replay of the long mixed Required saturation test."""
import argparse
from pathlib import Path
import sys

sys.dont_write_bytecode = True
import render
from render import paired


def aggregate(root):
    paired.verify(root)
    manifest = paired.read(root / "manifest.json")
    s = manifest["settings"]
    paired.require((s["messages"],s["warmup"],s["rounds"]) == (131072,512,4), "Unexpected long cohort population")
    reports = paired.read(root / "summary.json")
    paired.require(len(reports)==8, "Expected four baseline/candidate pairs")
    samples = {}
    for report in reports:
        request = report["request"]
        paired.require((request["case"],request["profile"],request["interval_ns"],request["credit"],
                        request["payload_work"],request["start_wait"]) ==
                       ("mixed-64-to-1024","recover-required",0,64,"precomputed","spin"), "Wrong long workload")
        d = paired.overhead.attempt_dir(root,request)
        received = paired.loss.raw_rows(d / "consumer.bin")
        accepted = paired.loss.raw_rows(d / "producer.bin")
        after = report["receipt_windows"]["beyond_cap"]
        paired.require(after["first_sequence"] == paired.CAP+1 and after["last_sequence"] == len(received),
                       "Unexpected long beyond-cap cut")
        # The cutoff is when both workers have completed their part of the
        # cutoff message. This is a stream interval with work already in flight.
        cutoff = max(received[paired.CAP-1][6],accepted[paired.CAP-1][5])
        end = max(received[-1][6],accepted[-1][5])
        paired.require(end > cutoff,"Invalid long completion interval")
        sample = dict(pair_throughput_per_second=report["pair_delivered_per_second"],
                      beyond_cap_completion_throughput_per_second=after["count"]*1e9/(end-cutoff),
                      actual_delivery_p99_ns=report["per_input"][0]["delivery_latency"]["p99_ns"],
                      actual_ack_p99_ns=report["per_input"][0]["completion_latency"]["p99_ns"],
                      beyond_cap_actual_delivery_p99_ns=after["actual_delivery"]["p99_ns"],
                      beyond_cap_actual_ack_p99_ns=after["actual_ack"]["p99_ns"])
        samples[request["round"],request["arm"]] = sample
    rounds = [1,2,3,4]
    return dict(host_label=manifest["host_label"],settings=s,rounds=rounds,
                binary_sha256={arm:manifest["builds"][arm]["binary_sha256"] for arm in render.ARMS},
                beyond_cap_messages=s["warmup"]+s["messages"]-paired.CAP,
                metrics={k:render.paired_metric(samples,k,rounds) for k in sample})


def length_figure(hosts, headline, output):
    import matplotlib
    matplotlib.use("Agg")
    from matplotlib import pyplot as plt
    from matplotlib.lines import Line2D
    paired.require(headline["format"]=="angaria-receipt-page-timing-v1", "Wrong short cohort aggregate")
    color = render.COLORS["recover-required"]
    fig,axes = plt.subplots(1,len(hosts),sharey=True,squeeze=False,figsize=(3.7*len(hosts)+1.8,5.6))
    fig.subplots_adjust(left=.22,right=.97,top=.75,bottom=.14,wspace=.16)
    fig.suptitle("Does the delivery p99 change last beyond 32,768 messages?",x=.025,y=.975,
                 ha="left",fontsize=15,fontweight="bold")
    fig.legend(handles=[Line2D([],[],marker="o",lw=0,color=color,markerfacecolor=face,label=label)
                        for face,label in (("white","Baseline"),(color,"1 MiB candidate"))],
               loc="upper left",bbox_to_anchor=(.02,.923),frameon=False,ncol=2)
    for ax,(host,long) in zip(axes[0],hosts.items()):
        short = headline["hosts"][host]
        paired.require(short["settings"]["messages"]==32768 and short["settings"]["warmup"]==512 and
                       short["host_label"]==long["host_label"] and short["binary_sha256"]==long["binary_sha256"],
                       "Short cohort differs in host, build or population")
        cells=[c for c in short["cells"] if (c["case"],c["profile"],c["interval_ns"]) ==
               ("mixed-64-to-1024","recover-required",0)]
        paired.require(len(cells)==1,"Expected one short mixed Required saturation cell")
        for group,metric in enumerate((cells[0]["metrics"]["actual_delivery_p99_ns"],long["metrics"]["actual_delivery_p99_ns"])):
            values=metric["by_round"]
            ys=[group*6+i for i in range(4)]
            for y,a,b in zip(ys,values["baseline"],values["candidate"]):
                ax.plot([a/1000,b/1000],[y,y],color=color,lw=1.2,alpha=.65)
                ax.scatter(a/1000,y,facecolor="white",edgecolor=color,s=43,zorder=3)
                ax.scatter(b/1000,y,color=color,s=17,zorder=4)
            a,b=(metric["median"][arm]/1000 for arm in render.ARMS)
            y=group*6+4
            ax.plot([a,b],[y,y],color=color,lw=3)
            ax.scatter(a,y,facecolor="white",edgecolor=color,s=76,zorder=3)
            ax.scatter(b,y,color=color,s=35,zorder=4)
        ax.axhline(5,color="#B9C2C7",lw=.8)
        ax.set_axisbelow(True)
        ax.grid(axis="x",alpha=.2)
        ax.spines[["top","right"]].set_visible(False)
        ax.set_title(long["host_label"],fontsize=12,fontweight="bold")
        ax.set_xlabel("Actual delivery p99 (µs)")
        ax.margins(x=.1)
    axes[0,0].set_ylim(10.7,-.7)
    axes[0,0].set_yticks([0,1,2,3,4,6,7,8,9,10],
        ["32,768 · Pair 1","Pair 2","Pair 3","Pair 4","Median","131,072 · Pair 1","Pair 2","Pair 3","Pair 4","Median"])
    for tick in axes[0,0].get_yticklabels():
        if "·" in tick.get_text() or tick.get_text()=="Median":
            tick.set_fontweight("bold")
    fig.text(.025,.035,"Mixed 64–1024 B, Required, saturated, 64 credits. Each length starts a fresh cohort after 512 warmup messages.",
             fontsize=9)
    fig.savefig(output,dpi=160)
    plt.close(fig)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--host",nargs=2,action="append",required=True,metavar=("LABEL","TIMINGS"))
    p.add_argument("--output",required=True,type=Path)
    p.add_argument("--headline",type=Path,help="Strict short-cohort aggregate (defaults to aggregate.json beside output)")
    args=p.parse_args()
    hosts={}
    for label,directory in args.host:
        paired.require(label not in hosts,"Duplicate host label")
        hosts[label]=aggregate(Path(directory))
    args.output.parent.mkdir(parents=True,exist_ok=True)
    headline = paired.read(args.headline or args.output.with_name("aggregate.json"))
    length_figure(hosts,headline,args.output.with_name("length-effect.png"))
    paired.write(args.output,dict(format="angaria-receipt-page-long-v1",hosts=hosts,
                 pair_throughput="All measured deliveries divided by time from first active actor to last actor end.",
                 beyond_cap_throughput="Post-cap deliveries divided by elapsed time between the two completion cuts, "
                                       "at sequence 16,384 and the final sequence. Each cut uses the later producer "
                                       "send-return or consumer ACK-return timestamp. Work can be in flight at the first cut."))


if __name__ == "__main__":
    main()
