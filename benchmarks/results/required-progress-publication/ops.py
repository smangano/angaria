#!/usr/bin/env python3
"""Build the private operation probe and replay its paired raw ledgers and clock stamps."""
import argparse
import hashlib
import json
import math
from pathlib import Path
import shlex
import statistics
import struct
import subprocess
import sys
import time

HERE=Path(__file__).resolve().parent
ARMS=("baseline","candidate")
ROW=struct.Struct("<8Q")


def require(condition,message):
    if not condition:
        raise ValueError(message)


def write(path,value):
    path.write_text(json.dumps(value,indent=2,sort_keys=True,allow_nan=False)+"\n")


def read(path):
    return json.loads(path.read_text())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def build(root, destination):
    root=root.resolve()
    destination=destination.resolve()
    destination.parent.mkdir(exist_ok=True,parents=True)
    require(not destination.exists(),"Destination worker already exists")
    target=root/"CMakeFiles/angaria_loss_comparison.dir"
    flags={}
    for line in (target/"flags.make").read_text().splitlines():
        if line.startswith("CXX_"):
            k,v=line.split(" = ",1)
            flags[k]=shlex.split(v)
    link=shlex.split((target/"link.txt").read_text())
    require(link.count("-o")==1 and any("loss_comparison.cpp.o" in arg for arg in link),"Unexpected worker link recipe")
    obj=destination.with_suffix(".o")
    src=HERE/"ops.cpp"
    compile_cmd=[link[0],*flags["CXX_DEFINES"],*flags["CXX_INCLUDES"],*flags["CXX_FLAGS"],"-c",str(src),"-o",str(obj)]
    link=[str(obj) if arg.endswith("/loss_comparison.cpp.o") else arg for arg in link]
    link[link.index("-o")+1]=str(destination)
    commands=[compile_cmd,link]
    with destination.with_suffix(".build.stdout").open("wb") as out, destination.with_suffix(".build.stderr").open("wb") as err:
        for command in commands:
            subprocess.run(command,cwd=root,stdout=out,stderr=err,check=True)
    write(destination.with_suffix(".build.json"),dict(commands=commands, flags=flags["CXX_FLAGS"],
          worker_source_sha256=digest(src),runtime_sha256=digest(root/"libangaria.a"),binary_sha256=digest(destination)))


def trials(settings):
    for i in range(settings["rounds"]):
        arms = ["baseline"] if settings["baseline_only"] else list(ARMS)
        if i % 2:
            arms.reverse()
        for j, arm in enumerate(arms):
            yield dict(attempt=i*len(arms)+j+1, round=i+1, arm=arm)


def attempt_dir(root,t):
    return root/("attempt-%03d" % t["attempt"])


def ledger(path, clock, count):
    data=path.read_bytes()
    def words(offset,n=1):
        return struct.unpack_from("<"+"Q"*n,data,offset)
    require(data[:8]==b"ANGAPROG" and struct.unpack_from("<HHI",data,8)==(3,0,4096), "Incorrect progress format")
    require(words(16,2)==(clock["session_high"],clock["pid"]) and struct.unpack_from("<4H",data,32)==(6,2,4,1),
            "Different session, consumer, Source, selection, or ACK mode")
    require(words(40,2)==(1,0) and words(72)==(len(data),) and words(144)==(count,), "Progress geometry differs")
    membership,source,inputs,groups,images,receipts=words(80,6)
    require((membership,source,inputs,groups,images,receipts)==(4096,4224,4352,4480,4480,8192) and
            len(data)==receipts+64*count and words(168)==(len(data),), "Incorrect fixed ledger layout")
    abi,sync,width=struct.unpack_from("<IHH",data,128)
    require(abi>0 and (sync,width)==(2,8) and words(136,6)==(3,count,0,1,len(data),0),
            "Wrong ABI/synchronization or presence/length fields")
    require(struct.unpack_from("<HHBBH",data,membership)==(4,3,1,1,0) and words(membership+8)==(1,) and
            words(membership+48,10)==(count,receipts,0,0,0,0,0,0,0,0), "Wrong Queue binding/receipt reservation")
    identities=[words(56,2),words(membership+16,2),words(membership+32,2)]
    require(len(set(identities))==3 and len({i[0] for i in identities})==1 and all(i[1] for i in identities),
            "Progress, producer, and connection file identities overlap")
    require(not any(data[184:256]) and not any(data[264:512]) and not any(data[520:membership]) and
            not any(data[images+1024:receipts]),"Reserved progress/control/image padding changed")
    require(words(256)==words(512)==(1+2*count,), "Selector/applied do not agree with every commit")
    require(words(source,16)==(7,count,0,0,0,0,0,1,0,0,0,0,0,0,0,0) and
            words(inputs,16)==(count,count,count,0,0,0,0,1,2*count+1,0,0,0,0,0,0,0),"Incorrect final working rows")
    # Reconstruct both surviving 512-byte operation images independently.
    # This also covers absent groups/gaps and every reserved byte.
    for ack in (False,True):
        image=bytearray(512)
        generation=2*count+int(ack)
        struct.pack_into("<3Q4H4Q",image,0,generation,clock["session_high"],clock["pid"],2,6,4,1,1,0,count,0)
        if ack:
            struct.pack_into("<8Q",image,64,7,count,0,0,0,0,0,1)
            struct.pack_into("<9Q",image,192,count,count,count,0,0,0,0,1,2*count+1)
        else:
            struct.pack_into("<8Q",image,64,7,count,1,count,count,1,2*count,1)
            struct.pack_into("<9Q",image,192,count-1,count-1,count,count,4096+128*count,
                             0,0,int(count>1),2*count-1 if count>1 else 0)
        struct.pack_into("<6Q",image,336,2 if ack else 1,7,count,3 if ack else 1,
                         2*count,2*count+1 if ack else 0)
        pos=images+512*int(ack)
        require(data[pos:pos+512]==image,"Stored issue/ACK image differs from expected bytes")
    for i,receipt in enumerate(struct.iter_unpack("<8Q",memoryview(data)[receipts:]),1):
        require(receipt==(2,7,i,3,2*i,2*i+1,0,0),f"Incorrect acknowledged receipt at sequence {i}")


def stats(samples,numer,denom):
    values=sorted(samples)
    def q(p):
        return values[math.ceil(len(values)*p)-1]*numer/denom
    return dict(count=len(values),mean_ns=sum(values)*numer/(len(values)*denom),
                p50_ns=q(.5),p99_ns=q(.99),maximum_ns=values[-1]*numer/denom)


def analyze(root,manifest,t):
    d=attempt_dir(root,t)
    s=manifest["settings"]
    require(read(d/"request.json")==t,"Request differs")
    invocation=read(d/"process.json")
    require(invocation["returncode"]==0 and not (d/"stderr.txt").read_bytes(), "Worker did not exit cleanly")
    argv=invocation["argv"]
    prefix=[] if s["cpu"] is None else ["taskset","--cpu-list",str(s["cpu"])]
    require(argv[:len(prefix)]==prefix and argv[len(prefix)]==manifest["builds"][t["arm"]]["binary"] and
            argv[-2:]==[str(s["warmup"]),str(s["messages"])] and len(argv)==len(prefix)+4 and
            Path(argv[-3]).name==d.name,"Incorrect worker invocation")
    clock=read(d/"stdout.txt")
    known={"darwin":"mach_absolute_time","linux":"CLOCK_MONOTONIC_RAW"}
    require(clock["clock"]==known[manifest["platform"]] and clock["pid"]==invocation["pid"]
            and clock["session_high"]>0 and clock["warmup"]==s["warmup"] and clock["measured"]==s["messages"]
            and clock["numer"]>0 and clock["denom"]>0, "Identity/clock differs")
    total=s["warmup"]+s["messages"]
    ledger(d/"progress.bin",clock,total)
    raw=(d/"operations.bin").read_bytes()
    require(len(raw)==total*ROW.size,"Truncated or extended operation sidecar")
    rows=list(ROW.iter_unpack(raw))
    previous=(0,0,0)
    for r in rows:
        require(0<r[0]<=r[1] and r[2]<=r[3]<=r[4]<=r[5] and r[6]<=r[7] and
                all(a<=b for a,b in zip(previous,(r[0],r[2],r[6]))),"Overlapping or reversed operation clocks")
        previous=(r[1],r[5],r[7])
    require(rows[-1][1]<=rows[0][2] and rows[-1][5]<=rows[0][6],"Control and measurement phases overlap")
    active=rows[s["warmup"]:]
    metrics={}
    for name,i in (("issue",2),("acknowledge",4),("clock_before",0),("clock_after",6)):
        metrics[name]=stats([r[i+1]-r[i] for r in active],clock["numer"],clock["denom"])
    return dict(request=t,clock=clock["clock"],metrics=metrics)


def collect(options):
    root=options.output.resolve()
    root.mkdir()
    settings={k:getattr(options,k) for k in ("rounds","messages","warmup","cpu")}
    settings["baseline_only"]=options.action=="baseline"
    require(1<=settings["rounds"]<=32 and 1<=settings["messages"]<=1048576 and 0<=settings["warmup"]<=8192,
            "Invalid study population")
    builds={}
    for arm in (["baseline"] if settings["baseline_only"] else ARMS):
        binary=getattr(options,arm).resolve(strict=True)
        build_data=read(binary.with_suffix(".build.json"))
        require(build_data["binary_sha256"]==digest(binary),"Binary differs from build")
        builds[arm]=dict(binary=str(binary),**build_data)
    if len(builds)==2:
        a,b=builds.values()
        require(a["flags"]==b["flags"] and a["worker_source_sha256"]==b["worker_source_sha256"] and
                a["runtime_sha256"]!=b["runtime_sha256"],"Expected matched worker/flags and distinct runtime archives")
    manifest=dict(format="angaria-progress-operations-v1",host=options.host_label,platform=sys.platform,
                  settings=settings,builds=builds)
    write(root/"manifest.json",manifest)
    reports=[]
    for t in trials(settings):
        d=attempt_dir(root,t)
        d.mkdir()
        write(d/"request.json",t)
        argv=[builds[t["arm"]]["binary"],str(d),str(settings["warmup"]),str(settings["messages"])]
        if settings["cpu"] is not None:
            argv=["taskset","--cpu-list",str(settings["cpu"]),*argv]
        write(d/"command.json",argv)
        with (d/"stdout.txt").open("wb") as out,(d/"stderr.txt").open("wb") as err:
            p=subprocess.Popen(argv,stdout=out,stderr=err)
            record=dict(argv=argv,pid=p.pid,start_ns=time.monotonic_ns())
            write(d/"process.json",record)
            try:
                p.wait(timeout=60)
            finally:
                if p.poll() is None:
                    p.kill()
                    p.wait()
                record.update(returncode=p.returncode,end_ns=time.monotonic_ns())
                write(d/"process.json",record)
        reports.append(analyze(root,manifest,t))
    write(root/"summary.json",reports)


def verify(root):
    m=read(root/"manifest.json")
    require(m["format"]=="angaria-progress-operations-v1","Wrong study format")
    expected=list(trials(m["settings"]))
    require(set(root.glob("attempt-*"))=={attempt_dir(root,t) for t in expected},"Attempt population differs")
    reports=[]
    sessions=set()
    for t in expected:
        d=attempt_dir(root,t)
        require(read(d/"command.json")==read(d/"process.json")["argv"],"Command transcript differs")
        clock=read(d/"stdout.txt")
        session=clock["session_high"],clock["pid"]
        require(session not in sessions,"Reused Session across fresh-store attempts")
        sessions.add(session)
        reports.append(analyze(root,m,t))
    require(read(root/"summary.json")==reports,"Summary differs from raw receipts/timing evidence")
    print("Verified",len(reports),"operation attempts",flush=True)
    return m,reports


def summarize(root):
    manifest,reports=verify(root)
    require(not manifest["settings"]["baseline_only"] and manifest["settings"]["rounds"]>=2,"Paired results required")
    result={}
    for name in ("issue","acknowledge","clock_before","clock_after"):
        metrics={}
        for statistic in ("mean_ns","p50_ns","p99_ns","maximum_ns"):
            values={arm:[r["metrics"][name][statistic] for r in reports if r["request"]["arm"]==arm] for arm in ARMS}
            a,b=[values[arm] for arm in ARMS]
            deltas=[y-x for x,y in zip(a,b)]
            changes=[100*d/x if x else None for d,x in zip(deltas,a)]
            valid=[v for v in changes if v is not None]
            metrics[statistic]=dict(by_round=values,median={arm:statistics.median(v) for arm,v in values.items()},
                                    percent_by_round=changes,median_percent=statistics.median(valid) if valid else None,
                                    percent_range=[min(valid),max(valid)] if valid else None,
                                    signs=dict(positive=sum(v>0 for v in deltas),negative=sum(v<0 for v in deltas),
                                               zero=deltas.count(0)))
        result[name]=metrics
    calibration=read(attempt_dir(root,reports[0]["request"])/"stdout.txt")
    return dict(host=manifest["host"],settings=manifest["settings"],metrics=result,
                ns_per_tick=calibration["numer"]/calibration["denom"],
                clock=reports[0]["clock"],build_sha256={k:v["binary_sha256"] for k,v in manifest["builds"].items()})


def render(roots,output):
    import matplotlib
    matplotlib.use("Agg")
    from matplotlib import pyplot as plt
    from matplotlib.lines import Line2D
    output.mkdir(parents=True,exist_ok=True)
    hosts={}
    for label,root in roots:
        require(label not in hosts,"Duplicate host")
        hosts[label]=summarize(Path(root))
    fig,axes=plt.subplots(1,len(hosts),squeeze=False,sharey=True,figsize=(4.0*len(hosts)+1.6,4.9))
    fig.subplots_adjust(left=.19,right=.97,top=.75,bottom=.23,wspace=.20)
    fig.suptitle("Time spent issuing and acknowledging a delivery",x=.025,y=.975,ha="left",fontsize=16,fontweight="bold")
    color="#176DB2"
    fig.legend(handles=[Line2D([],[],lw=0,marker="o",color=color,markerfacecolor=face,label=label)
                        for face,label in (("white","Baseline"),(color,"Candidate"))],
               loc="upper left",bbox_to_anchor=(.015,.92),ncol=2,frameon=False)
    for ax,(_,data) in zip(axes[0],hosts.items()):
        for group,op in enumerate(("issue","acknowledge")):
            for index,statistic in enumerate(("mean_ns","p50_ns","p99_ns")):
                y=group*4+index
                m=data["metrics"][op][statistic]
                a,b=(m["median"][arm] for arm in ARMS)
                # Show the spread of independent run-level statistics, not
                # percentiles pooled across unrelated process lifetimes.
                for arm,dy in (("baseline",-.12),("candidate",.12)):
                    runs=m["by_round"][arm]
                    ax.plot([min(runs),max(runs)],[y+dy,y+dy],lw=.9,alpha=.55,color=color)
                    ax.scatter(runs,[y+dy]*len(runs),s=7,color=color,alpha=.45)
                ax.plot([a,b],[y,y],color=color,lw=2)
                ax.scatter(a,y,facecolor="white",edgecolor=color,s=64,zorder=3)
                ax.scatter(b,y,color=color,s=24,zorder=4)
        ax.set_title(data["host"],fontsize=12,fontweight="bold")
        ax.set_xlabel("Nanoseconds per call")
        ax.set_axisbelow(True)
        ax.grid(axis="x",alpha=.2)
        ax.spines[["top","right"]].set_visible(False)
        ax.margins(x=.13)
        clock=data["metrics"]
        before=clock["clock_before"]["mean_ns"]["median"]["baseline"]
        after=clock["clock_after"]["mean_ns"]["median"]["baseline"]
        ax.text(.5,-.26,f"Baseline clock-only mean: {before:.1f} / {after:.1f} ns (before / after)",
                transform=ax.transAxes,fontsize=8,ha="center")
    ax=axes[0,0]
    ax.set_ylim(6.7,-.7)
    ax.set_yticks([0,1,2,4,5,6],["Issue · mean","p50","p99","Acknowledge · mean","p50","p99"])
    fig.text(.025,.025,"Large points show run medians; small points show individual runs. Raw call times include clock-read cost.",
             fontsize=9)
    fig.savefig(output/"operation-costs.png",dpi=160)
    plt.close(fig)
    write(output/"operation-costs.json",dict(format="angaria-progress-operations-summary-v1",hosts=hosts,
        clock_semantics="macOS uses mach_absolute_time ticks converted with mach_timebase_info. "
                        "Linux uses CLOCK_MONOTONIC_RAW in nanoseconds. Two timer stamps surround each call; "
                        "raw inclusive elapsed times retain timer overhead. Controls are adjacent timer reads "
                        "before opening and after closing the store, outside the operation loop."))


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    p=parser.add_subparsers(dest="action",required=True)
    b=p.add_parser("build")
    b.add_argument("root",type=Path)
    b.add_argument("destination",type=Path)
    for name in ("collect","baseline"):
        c=p.add_parser(name)
        c.add_argument("baseline",type=Path)
        if name=="collect":
            c.add_argument("candidate",type=Path)
        c.add_argument("output",type=Path)
        c.add_argument("--host-label",required=True)
        c.add_argument("--cpu",type=int)
        for key,default in (("rounds",4),("messages",32768),("warmup",512)):
            c.add_argument("--"+key,type=int,default=default)
    v=p.add_parser("verify")
    v.add_argument("root",type=Path)
    r=p.add_parser("render")
    r.add_argument("--host",nargs=2,action="append",required=True,metavar=("LABEL","PAIRED_RAW"))
    r.add_argument("--output",type=Path,required=True)
    opt=parser.parse_args()
    if opt.action=="build":
        build(opt.root,opt.destination)
    elif opt.action=="verify":
        verify(opt.root)
    elif opt.action=="render":
        render(opt.host,opt.output)
    else:
        collect(opt)


if __name__=="__main__":
    main()
