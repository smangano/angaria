#!/usr/bin/env python3
"""Paired timing of the 1 MiB receipt preparation experiment. Times are nanoseconds."""
import argparse
from pathlib import Path
import platform
import resource
import subprocess
import sys
import traceback

sys.dont_write_bytecode = True
HERE = Path(__file__).resolve()
sys.path.insert(0, str(HERE.parents[1] / "benchmark-overhead"))
import overhead

loss = overhead.loss
read, require, write = overhead.read, overhead.require, loss.write_json
FORMAT = "angaria-receipt-pages-paired-v1"
CAP = 16_384


def plan(settings):
    cells = [("fixed-64", "recover-none", 0)]
    for case, interval in zip(overhead.CASES, (settings["fixed_interval_ns"], settings["mixed_interval_ns"])):
        cells.extend([(case, "recover-required", 0), (case, "recover-required", interval)])
    if settings.get("long_mixed"):
        cells = [("mixed-64-to-1024", "recover-required", 0)]
    requests = []
    for rotation in range(settings["rounds"]):
        for offset in range(len(cells)):
            index = (rotation + offset) % len(cells)
            case, profile, interval = cells[index]
            order = ("baseline", "candidate")
            if (index + rotation) % 2:
                order = order[::-1]
            for arm in order:
                requests.append(dict(attempt=len(requests)+1, round=rotation+1, arm=arm, case=case,
                                     profile=profile, credit=64, interval_ns=interval,
                                     start_wait="spin", payload_work="precomputed"))
    return requests


class SetupAccounting(loss.source.Workers):
    """One fresh coordinator per attempt. Its first and only reaped child at setup exit is setup."""
    def __init__(self, directory, timeout):
        before = resource.getrusage(resource.RUSAGE_CHILDREN)
        require(before.ru_maxrss == before.ru_minflt == before.ru_majflt == 0, "Coordinator has prior child usage")
        super().__init__(directory, timeout)

    def record(self, value):
        if value["kind"] == "exit" and value["worker"] == "setup":
            usage = resource.getrusage(resource.RUSAGE_CHILDREN)
            value.update(ru_maxrss=usage.ru_maxrss, ru_minflt=usage.ru_minflt, ru_majflt=usage.ru_majflt)
        super().record(value)


def run_trial(root, index):
    manifest = read(root / "manifest.json")
    settings = manifest["settings"]
    trial = plan(settings)[index-1]
    directory = overhead.attempt_dir(root, trial)
    require(read(directory / "request.json") == trial, "Wrong attempt request")
    loss.execute(Path(manifest["builds"][trial["arm"]]["binary"]), trial, overhead.workload(settings, trial),
                 directory, 95, 100, settings["cpu_pair"], worker_factory=SetupAccounting)


def window_metrics(rows, t0, warmup, interval, required):
    result = dict(first_sequence=rows[0][2], last_sequence=rows[-1][2], count=len(rows))
    timestamps = [("actual_delivery", 5)]
    if required:
        timestamps.append(("actual_ack", 6))
    for name, column in timestamps:
        result[name] = loss.loss_quantiles([r[column]-r[4] for r in rows])
        if interval:
            result[name.replace("actual", "scheduled")] = loss.loss_quantiles([
                r[column] - (t0 + (r[2] - warmup - 1)*interval) for r in rows])
    if interval:
        result["offer_lateness"] = loss.loss_quantiles([r[4] - (t0 + (r[2]-warmup-1)*interval) for r in rows])
    return result


def analyze(manifest, directory, trial):
    settings = manifest["settings"]
    build = manifest["builds"][trial["arm"]]
    report = overhead.analyze(directory, dict(settings=settings, version=build["version"], binary=build["binary"]), trial)
    control = [loss.load_json(line) for line in (directory / "control.jsonl").read_text().splitlines()]
    setup_events = [e for e in control if e["worker"] == "setup"]
    require([e["kind"] for e in setup_events] == ["start", "exit"] and setup_events[-1]["returncode"] == 0,
            "Incomplete setup transcript")
    start, end = setup_events
    units = 1 if manifest["system"] == "Darwin" else 1024
    require(all(type(end[k]) is int and end[k] >= 0 for k in ("ru_maxrss", "ru_minflt", "ru_majflt"))
            and end["ru_maxrss"] > 0 and end["observed_ns"] >= start["observed_ns"], "Invalid setup usage")
    report["setup"] = dict(observed_elapsed_ns=end["observed_ns"]-start["observed_ns"],
                           peak_rss_bytes=end["ru_maxrss"]*units, minor_faults=end["ru_minflt"],
                           major_faults=end["ru_majflt"])
    warmup = settings["warmup"]
    t0 = read(directory / "done.json")["producer"]["t0_ns"]
    rows = loss.raw_rows(directory / "consumer.bin")
    report["receipt_windows"] = {}
    for name, first, last in (("first_half", warmup+1, CAP//2), ("second_half", CAP//2+1, CAP),
                              ("beyond_cap", max(warmup,CAP)+1, len(rows))):
        selected = rows[max(first-1,warmup):last]
        if selected:
            report["receipt_windows"][name] = window_metrics(selected, t0, warmup, trial["interval_ns"],
                                                              trial["profile"] == "recover-required")
    require(sum(w["count"] for w in report["receipt_windows"].values()) == report["delivered"],
            "Window populations differ")
    return report


def build_info(binary, output):
    binary = binary.resolve(strict=True)
    cache_file = binary.parent / "CMakeCache.txt"
    cache = loss.provenance.cache_values(cache_file)
    source = Path(cache["CMAKE_HOME_DIRECTORY"])
    output.mkdir()
    (output / "CMakeCache.txt").write_bytes(cache_file.read_bytes())
    flags = {}
    evidence = {}
    for target in ("angaria", "angaria_loss_comparison"):
        file = binary.parent / "CMakeFiles" / (target + ".dir") / "flags.make"
        target_file = output / (target + ".flags.make")
        target_file.write_bytes(file.read_bytes())
        evidence[target_file.name] = loss.sha256(target_file)
        flags[target] = [line for line in file.read_text().splitlines() if line.startswith(("CXX_FLAGS =", "CXX_DEFINES ="))]
        require(any(f.startswith("CXX_FLAGS =") for f in flags[target]), "Missing measured compiler flags")
    source_files = {}
    for name in ("src/recorded_progress.cpp", "benchmarks/loss_comparison.cpp"):
        target_file = output / Path(name).name
        # build-pair.sh freezes this source beside the binary before applying
        # the candidate patch in its shared build directory.
        original = binary.parent / Path(name).name if name.startswith("src/") else source / name
        target_file.write_bytes(original.read_bytes())
        source_files[name] = loss.sha256(target_file)
        evidence[target_file.name] = source_files[name]
    version_path = binary.parent / "VERSION"
    version = (version_path if version_path.exists() else source / "VERSION").read_text().strip()
    evidence[cache_file.name] = loss.sha256(output / cache_file.name)
    return dict(binary=str(binary), binary_sha256=loss.sha256(binary), version=version, flags=flags,
                compiler=cache.get("CMAKE_CXX_COMPILER"), build_type=cache.get("CMAKE_BUILD_TYPE"),
                source_files=source_files, evidence_sha256=evidence)


def check_builds(root, manifest):
    require(manifest["format"] == FORMAT and manifest["system"] in ("Darwin","Linux"), "Unknown study format/host")
    a,b = [manifest["builds"][k] for k in ("baseline","candidate")]
    require(all(a[k]==b[k] for k in ("version","flags","compiler","build_type")) and a["build_type"] == "Release",
            "Incompatible build configurations")
    require(a["source_files"]["benchmarks/loss_comparison.cpp"] == b["source_files"]["benchmarks/loss_comparison.cpp"],
            "Workers have different sources")
    for arm, build in manifest["builds"].items():
        for name, digest in build["evidence_sha256"].items():
            require(loss.sha256(root / arm / name) == digest, "Changed build evidence: " + arm + "/" + name)
    require(a["binary_sha256"] != b["binary_sha256"] and
            a["source_files"]["src/recorded_progress.cpp"] != b["source_files"]["src/recorded_progress.cpp"],
            "Expected distinct baseline and candidate receipt implementations")


def collect(options):
    root = options.output.resolve()
    root.mkdir()
    keys = ("rounds","messages","warmup","cpu_pair","fixed_interval_ns","mixed_interval_ns")
    settings = {k:getattr(options,k) for k in keys}
    if options.long_mixed:
        settings["long_mixed"] = True
    require(1 <= settings["rounds"] <= 20 and 0 <= settings["warmup"] < CAP//2 and
            1 <= settings["messages"] <= 1048576 and min(settings["fixed_interval_ns"],settings["mixed_interval_ns"]) > 0,
            "Invalid trial population or pacing")
    builds = {k:build_info(getattr(options,k),root/k) for k in ("baseline","candidate")}
    manifest = dict(format=FORMAT, host_label=options.host_label, system=platform.system(), builds=builds,
                    settings=settings, prepared_receipts=CAP)
    write(root / "manifest.json", manifest)
    check_builds(root, manifest)
    reports = []
    for trial in plan(settings):
        d = overhead.attempt_dir(root,trial)
        d.mkdir()
        write(d / "request.json",trial)
        try:
            with (d / "coordinator.stdout.txt").open("wb") as out, (d / "coordinator.stderr.txt").open("wb") as err:
                subprocess.run([sys.executable, "-B", str(HERE), "_trial", str(root), str(trial["attempt"])],
                               stdout=out, stderr=err, check=True)
            reports.append(analyze(manifest,d,trial))
        except BaseException:
            (d / "failure.txt").write_text(traceback.format_exc())
            raise
    write(root / "summary.json", reports)


def verify(root):
    manifest = read(root / "manifest.json")
    check_builds(root,manifest)
    trials = plan(manifest["settings"])
    require(manifest["prepared_receipts"] == CAP and set(root.glob("attempt-*")) ==
            {overhead.attempt_dir(root,t) for t in trials}, "Attempt count or prefix differs")
    reports = []
    for t in trials:
        d = overhead.attempt_dir(root,t)
        require(read(d / "request.json") == t and not (d / "coordinator.stderr.txt").read_bytes() and
                not (d / "coordinator.stdout.txt").read_bytes(), "Unexpected request or coordinator output")
        reports.append(analyze(manifest,d,t))
    require(read(root / "summary.json") == reports, "Summary differs from verified raw")
    print("Verified",len(reports),"attempts")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    command = parser.add_subparsers(dest="action",required=True)
    c = command.add_parser("collect")
    for key in ("baseline","candidate","output"):
        c.add_argument(key,type=Path)
    c.add_argument("--host-label",required=True)
    c.add_argument("--long-mixed", action="store_true", help="Measure only the saturated mixed Required stream")
    c.add_argument("--cpu-pair",nargs=2,type=int)
    for k in ("fixed","mixed"):
        c.add_argument("--"+k+"-interval-ns",type=int,required=True)
    for k,default in (("warmup",512),("messages",32768),("rounds",4)):
        c.add_argument("--"+k,type=int,default=default)
    v = command.add_parser("verify")
    v.add_argument("output",type=Path)
    w = command.add_parser("_trial")
    w.add_argument("output",type=Path)
    w.add_argument("index",type=int)
    opt = parser.parse_args()
    if opt.action == "collect":
        collect(opt)
    elif opt.action == "verify":
        verify(opt.output)
    else:
        run_trial(opt.output,opt.index)


if __name__ == "__main__":
    main()
