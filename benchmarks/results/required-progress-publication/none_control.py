#!/usr/bin/env python3
"""Independent Mac None-mode follow-up. Eight paired rounds in each of A/A and A/B."""
import argparse
from pathlib import Path
import platform
from statistics import median
import sys
import traceback

sys.dont_write_bytecode = True
import transport as tr

FORMAT = "angaria-none-fixed-saturation-control-v1"
SETTINGS = dict(rounds=8, messages=131072, warmup=512, cpu_pair=None)


def plan():
    result = []
    # Cross three independent order factors exactly once. The first block is
    # A/A, followed by A/B; each cohort runs first in four of eight blocks.
    for block in range(8):
        for cohort in (("ab","aa") if block & 1 else ("aa","ab")):
            reverse = block & (2 if cohort == "aa" else 4)
            for arm in (tr.ARMS[::-1] if reverse else tr.ARMS):
                result.append(dict(attempt=len(result)+1, round=block+1, cohort=cohort, arm=arm,
                                   binary_arm="baseline" if cohort=="aa" else arm, case="fixed-64",
                                   profile="recover-none", credit=64, interval_ns=0,
                                   payload_work="precomputed", start_wait="spin"))
    return result


def check(root,m):
    tr.require(m["format"]==FORMAT and m["system"]=="Darwin" and m["settings"]==SETTINGS,
               "Expected the Mac long fixed None follow-up")
    tr.check_builds(root,dict(m,format=tr.FORMAT))


def collect(opts):
    root=opts.output.resolve()
    root.mkdir()
    builds={arm:tr.freeze(getattr(opts,arm).resolve(strict=True),root/arm) for arm in tr.ARMS}
    m=dict(format=FORMAT,system=platform.system(),host_label=opts.host_label,settings=SETTINGS,builds=builds)
    tr.write(root/"manifest.json",m)
    check(root,m)
    reports=[]
    for trial in plan():
        directory=tr.overhead.attempt_dir(root,trial)
        directory.mkdir()
        tr.write(directory/"request.json",trial)
        try:
            binary=Path(builds[trial["binary_arm"]]["binary"])
            tr.loss.execute(binary,trial,tr.overhead.workload(SETTINGS,trial),directory,95,100)
            reports.append(tr.analyze(root,m,trial))
        except BaseException:
            (directory/"failure.txt").write_text(traceback.format_exc())
            raise
        print(directory.name,trial["cohort"],trial["arm"],flush=True)
    tr.write(root/"summary.json",reports)


def metric(values):
    a,b=(values[arm] for arm in tr.ARMS)
    changes=[100*(y-x)/x for x,y in zip(a,b)]
    return dict(by_round=values,median={k:median(v) for k,v in values.items()},
                paired_percent_by_round=changes,median_paired_percent=median(changes),
                paired_percent_range=[min(changes),max(changes)],
                signs=dict(negative=sum(x<0 for x in changes),positive=sum(x>0 for x in changes),
                           zero=changes.count(0)))


def verify(root,output):
    m=tr.read(root/"manifest.json")
    check(root,m)
    trials=plan()
    tr.require(set(root.glob("attempt-*"))=={tr.overhead.attempt_dir(root,t) for t in trials},"Trial set differs")
    reports=[tr.analyze(root,m,t) for t in trials]
    tr.require(tr.read(root/"summary.json")==reports,"Stored summaries differ from restored raw")
    cohorts={}
    for cohort in ("aa","ab"):
        result={}
        for r in reports:
            t=r["request"]
            if t["cohort"]!=cohort:
                continue
            n=r["delivered"]
            result[t["round"],t["arm"]]=dict(pair_throughput_per_second=r["pair_delivered_per_second"],
                    producer_cpu_ns_per_message=r["producer_cpu_ns"]/n,
                    consumer_cpu_ns_per_message=r["consumer_cpu_ns"]/n,
                    delivery_p99_ns=r["per_input"][0]["delivery_latency"]["p99_ns"])
        metrics={key:metric({arm:[result[i,arm][key] for i in range(1,9)] for arm in tr.ARMS})
                 for key in result[1,"baseline"]}
        cohorts[cohort]=dict(binary_arms=dict(baseline="baseline",candidate="baseline" if cohort=="aa" else "candidate"),
                             rounds=list(range(1,9)),metrics=metrics)
    if output:
        output.parent.mkdir(parents=True,exist_ok=True)
        tr.write(output,dict(format=FORMAT,host=m["host_label"],settings=SETTINGS,cohorts=cohorts,
                             binary_sha256={arm:b["binary_sha256"] for arm,b in m["builds"].items()}))
    print("Verified",len(reports),"attempts and",sum(r["delivered"] for r in reports),"measured deliveries")


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    sub=p.add_subparsers(dest="action",required=True)
    c=sub.add_parser("collect")
    for key in ("baseline","candidate","output"):
        c.add_argument(key,type=Path)
    c.add_argument("--host-label",default="Mac Studio")
    v=sub.add_parser("verify")
    v.add_argument("raw",type=Path)
    v.add_argument("--output",type=Path,help="Write the verified none-control.json aggregate")
    opts=p.parse_args()
    if opts.action=="collect":
        collect(opts)
    else:
        verify(opts.raw,opts.output)
