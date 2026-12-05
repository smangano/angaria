#!/usr/bin/env python3
"""Collect and strictly reconstruct the Step 7.4 matched endpoint-wait study."""

import argparse
import csv
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import platform
import re
import statistics
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
import run_ipc_comparison as ipc
import source_selection_study as source

FORMAT = "angaria-endpoint-waits-v1"
require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256
DIRECT = "angaria_source_selection_comparison"
FOCUS = "angaria_receive_wait_cost"


def plan(options):
    linux, smoke, rounds = (options[name] for name in ("eventfd", "smoke", "rounds"))
    core = dict(layout="distinct", warmup=16 if smoke else 2048, ring_slots=64, budget_ms=60000,
                burst_messages=8)
    scenarios = {}
    for inputs, width, sparse in ((1, 64, False), (1, 256, False), (1, 1024, False),
                                  (1, 64, True), (2, 64, False), (2, 256, True)):
        count = 32 if smoke else 1024 if sparse else 32768 if width == 64 and inputs == 1 else 8192
        name = f"{'sparse' if sparse else 'sustained'}-n{inputs}-p{width}"
        scenarios[name] = dict(core, inputs=inputs, payload_bytes=width, messages=count,
                               burst_gap_us=2000 if sparse else 0)
    lanes = [("candidate", "nanomsg", "nanomsg"), ("candidate", "spin", "rr-none"),
             ("candidate", "spin", "rr-required")]
    backends = ["spin"]
    if linux:
        lanes += [("candidate", "eventfd", "rr-none"), ("candidate", "eventfd", "rr-required")]
        backends.append("eventfd")
    attempts = []
    for index in range(rounds):
        names = list(scenarios)
        for name in (names if index % 2 == 0 else reversed(names)):
            spec = scenarios[name]
            choices = lanes.copy()
            if spec["payload_bytes"] == 64:
                choices += [("baseline", "spin", "rr-none"), ("baseline", "spin", "rr-required")]
            offset = (index + names.index(name)) % len(choices)
            for position, (revision, wait, profile) in enumerate(choices[offset:] + choices[:offset], 1):
                attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, position=position, case=name,
                                     study="transport", revision=revision, wait=wait, profile=profile))
        for position, wait in enumerate(backends if index % 2 == 0 else reversed(backends), 1):
            attempts.append(dict(attempt=len(attempts) + 1, round=index + 1, position=position, case="empty-source",
                                 study="focus", revision="candidate", wait=wait, profile="rr-none"))
    return scenarios, attempts


def check_options(options):
    require(type(options["eventfd"]) is bool and type(options["smoke"]) is bool and
            options["rounds"] in ((1,) if options["smoke"] else (3, 6, 12)), "Invalid run dimensions")
    cpus = options["cpus"]
    require(cpus is None or (len(cpus) == 3 and len(set(cpus)) == 3 and
                            all(type(cpu) is int and cpu >= 0 for cpu in cpus)), "Use distinct consumer and producer CPU IDs")


def build_snapshot(directory, commit, include_focus):
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Require full runtime commit IDs")
    cache = directory / "CMakeCache.txt"
    settings = source.provenance.cache_values(cache)
    require(settings.get("CMAKE_BUILD_TYPE") == "Release" and settings.get("ANGARIA_ENABLE_DIAGNOSTICS") == "OFF" and
            settings.get("ANGARIA_ENABLE_CACHEGRIND") == "OFF", "Require uninstrumented Release binaries")
    root = Path(settings["CMAKE_HOME_DIRECTORY"])
    files = [*root.glob("src/*"), *root.glob("include/angaria/**/*"), root / "CMakeLists.txt", root / "VERSION",
             *(root / "benchmarks" / name for name in ("source_selection_comparison.cpp", "ipc_comparison_support.h"))]
    if include_focus:
        files.append(root / "benchmarks" / "receive_wait_cost.cpp")
    return dict(commit=commit, version=(root / "VERSION").read_text().strip(),
                source=str(root), source_sha256={str(path.relative_to(root)): sha256(path) for path in sorted(files)
                                                if path.is_file()}, cache_sha256=sha256(cache),
                binaries={name: dict(path=str(directory / name), sha256=sha256(directory / name))
                          for name in ((DIRECT, FOCUS) if include_focus else (DIRECT,))})


def arguments(manifest, request):
    options = manifest["options"]
    case = manifest["scenarios"].get(request["case"], manifest["scenarios"]["sustained-n1-p64"])
    case = dict(case, receive_wait=request["wait"])
    binaries = manifest["builds"][request["revision"]]["binaries"]
    binary = binaries[DIRECT]["path"]
    cpus = options["cpus"]
    affinity = None if cpus is None else {"consumer": cpus[0], **{
        f"producer-{index}": cpus[index + 1] for index in range(case["inputs"])}}
    return binary, case, affinity


def recorded_command(output, name, command, timeout):
    write_json(output / (name + ".command.json"), command)
    with (output / (name + ".stdout.txt")).open("wb") as stdout, (output / (name + ".stderr.txt")).open("wb") as stderr:
        result = subprocess.run(command, stdout=stdout, stderr=stderr, timeout=timeout, check=False)
    require(result.returncode == 0, f"{name} failed with exit {result.returncode}")


def focus_counts(manifest):
    return (2, 8) if manifest["options"]["smoke"] else (8, 128)


def focus_command(manifest, binary, session, affinity):
    idle, cancel = focus_counts(manifest)
    return source.with_affinity([binary, str(session), str(idle), str(cancel)],
                                affinity["consumer"] if affinity else None)


def execute(output, manifest, request):
    binary, case, affinity = arguments(manifest, request)
    if request["study"] == "transport":
        source.execute(binary, request, case, output, 120, 50, affinity)
    else:
        candidate = manifest["builds"]["candidate"]["binaries"][FOCUS]["path"]
        with tempfile.TemporaryDirectory(prefix="await-", dir="/tmp") as temporary:
            session = Path(temporary) / "s"
            recorded_command(output, "setup", source.command(binary, "setup", request["profile"], case, session), 20)
            recorded_command(output, "focus", focus_command(manifest, candidate, session, affinity), 20)


def verify_focus(directory, manifest, request, binary, case, affinity):
    args = load_json((directory / "setup.command.json").read_text())
    session = args[args.index("--directory") + 1]
    require(args == source.command(binary, "setup", request["profile"], case, session), "Focus setup command differs")
    setup = load_json((directory / "setup.stdout.txt").read_text())
    require(setup["event"] == "SETUP" and setup["version"] == manifest["builds"]["candidate"]["version"] and
            all(setup[name] == value for name, value in case.items()), "Focus setup version or workload differs")
    focus = manifest["builds"]["candidate"]["binaries"][FOCUS]["path"]
    require(load_json((directory / "focus.command.json").read_text()) == focus_command(manifest, focus, session, affinity),
            "Focus worker command differs")
    require(all((directory / (name + ".stderr.txt")).stat().st_size == 0 for name in ("setup", "focus")),
            "Successful focus worker emitted stderr")
    return read_focus_samples(directory, *focus_counts(manifest))


def read_focus_samples(directory, idle, cancel):
    with (directory / "focus.stdout.txt").open(newline="") as stream:
        rows = csv.DictReader(stream)
        fields = ("start_ns", "deadline_ns", "cancel_ns", "finish_ns", "cpu_ns")
        require(rows.fieldnames == ["operation", *fields], "Focus sample CSV header differs")
        raw = [(row["operation"], *(int(row[field]) for field in fields)) for row in rows]
    require([row[0] for row in raw] == ["idle"] * idle + ["cancel"] * cancel, "Focus sample populations differ")
    overshoots, stop_latency = [], []
    wall, cpu_total, previous_end = 0, 0, 0
    for action, start, deadline, stop, end, cpu in raw:
        require(previous_end <= start < end, "Focus clock order differs")
        previous_end = end
        if action == "idle":
            require(deadline == start + 25_000_000 and deadline <= end and stop == 0 and cpu >= 0,
                    "Wrong idle deadline or process CPU")
            overshoots.append(end - deadline)
            wall += end - start
            cpu_total += cpu
        else:
            require(deadline == start + 2_000_000_000 and start <= stop <= end < deadline and cpu == 0,
                    "Wrong stop-to-return population")
            stop_latency.append(end - stop)
    return dict(idle_cpu_pct=100 * cpu_total / wall, deadline_overshoot_p99_ns=source.quantiles(overshoots)["p99_ns"],
                stop_to_return_p99_ns=source.quantiles(stop_latency)["p99_ns"], idle_samples=idle, cancel_samples=cancel)


def verify_attempt(directory, manifest, request):
    binary, case, affinity = arguments(manifest, request)
    if request["study"] == "focus":
        return verify_focus(directory, manifest, request, binary, case, affinity)
    version = manifest["builds"][request["revision"]]["version"]
    report = source.validate_attempt(directory, request, case, version, manifest["dependency"], affinity, binary)
    done = load_json((directory / "actors.json").read_text())["done"]["consumer"]
    cpu_pct = 100 * (done["user_ns"] + done["system_ns"]) / (done["phase_end_ns"] - done["phase_start_ns"])
    inputs = report["per_input"]
    return dict(verified_messages=report["delivered"], completed_messages_per_second=report["completed_per_second"],
                consumer_cpu_pct=cpu_pct, delivery_p99_ns=max(row["delivery"]["p99_ns"] for row in inputs),
                acknowledgment_p99_ns=max(row["acknowledgment"]["p99_ns"] for row in inputs)
                if report["acknowledgments"] else None, per_input=inputs)


def summarize(reports):
    grouped = {}
    for report in reports:
        request = report["request"]
        lane = " ".join(request[field] for field in ("revision", "wait", "profile"))
        grouped.setdefault(request["case"], {}).setdefault(lane, []).append(report["metrics"])
    return {case: {lane: {name: dict(median=statistics.median(values), min=min(values), max=max(values))
                          for name in runs[0] if isinstance(runs[0][name], (int, float))
                          for values in [[run[name] for run in runs]]}
                   for lane, runs in lanes.items()} for case, lanes in grouped.items()}


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    check_options(manifest["options"])
    scenarios, requests = plan(manifest["options"])
    require(manifest["format"] == FORMAT and manifest["complete"] and manifest["failures"] == [] and
            manifest["scenarios"] == scenarios and manifest["attempts"] == requests, "Incomplete or changed study")
    # JSON canonicalizes object keys. Rebuild the original option order for
    # comparison against the exact argument vectors recorded by the actors.
    manifest["scenarios"] = scenarios
    expected_archives = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in requests}
    require(set(manifest["raw_sha256"]) == expected_archives and
            {str(path.relative_to(output)) for path in (output / "raw").iterdir()} == expected_archives,
            "Raw attempts differ from the original plan")
    reports = []
    for request in requests:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        target = output / name
        require(sha256(target) == manifest["raw_sha256"][name], "Raw attempt checksum failed")
        with tempfile.TemporaryDirectory(prefix="await-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(target, directory)
            require(load_json((directory / "request.json").read_text()) == request, "Raw attempt identity differs")
            reports.append(dict(request=request, metrics=verify_attempt(directory, manifest, request)))
    require(reports == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "Reconstructed attempt results differ")
    require(summarize(reports) == load_json((output / "summary.json").read_text()), "Reconstructed summary differs")
    print(f"Verified {len(reports)} original endpoint-wait attempts")
    return manifest, reports


def render(inputs, output):
    # Regenerating the figure requires the original accepted and received rows.
    hosts = [(manifest["host"]["label"], summarize(reports)) for manifest, reports in map(verify, inputs)]
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    profiles = ("nanomsg", "rr-required", "rr-none")
    colors = dict(zip(profiles, ("#B3550A", "#176DB2", "#15735E")))
    labels = dict(zip(profiles, ("nanomsg", "Angaria Required", "Angaria None")))
    lanes = (("nanomsg", "nanomsg"), ("spin", "rr-required"), ("eventfd", "rr-required"),
             ("spin", "rr-none"), ("eventfd", "rr-none"))
    fig, axes = plt.subplots(len(hosts), 3, figsize=(13, 3 * len(hosts) + 1), squeeze=False)
    panels = (("sustained-n1-p64", "completed_messages_per_second", "Sustained throughput (k messages/s)", 1e3),
              ("sparse-n1-p64", "delivery_p99_ns", "Sparse delivery p99 (µs)", 1e3),
              ("sparse-n1-p64", "consumer_cpu_pct", "Sparse consumer CPU (%)", 1))
    for row, (host, summary) in enumerate(hosts):
        for column, (case, metric, label, scale) in enumerate(panels):
            ax = axes[row, column]
            for index, (backend, profile) in enumerate(lanes):
                lane = summary[case].get(f"candidate {backend} {profile}")
                if lane is None:
                    continue
                stats = {name: value / scale for name, value in lane[metric].items()}
                ax.bar(index, stats["median"], color=colors[profile], edgecolor=colors[profile],
                       hatch="//" if backend == "eventfd" else None, alpha=0.62 if backend == "eventfd" else 1.0)
                ax.errorbar(index, stats["median"], yerr=[[stats["median"] - stats["min"]],
                                                          [stats["max"] - stats["median"]]],
                            color="#222222", capsize=3, fmt="none", lw=1)
            ax.set_xticks(range(len(lanes)), [labels[profile] + ("\n" + backend if profile != "nanomsg" else "")
                                              for backend, profile in lanes], rotation=25, ha="right", fontsize=8)
            ax.set_title(f"{host} · {label}")
            ax.grid(alpha=0.18, axis="y")
    fig.suptitle("Step 7.4 matched 64-byte delivery\nBars are medians and error bars show the full run range")
    fig.tight_layout()
    fig.savefig(output, dpi=160)
    plt.close(fig)


def collect(args):
    settings = dict(eventfd=args.eventfd, smoke=args.smoke, rounds=1 if args.smoke else args.rounds, cpus=args.cpus)
    check_options(settings)
    require(args.cpus is None or sys.platform.startswith("linux"), "CPU pinning is supported on Linux")
    require(not args.eventfd or sys.platform.startswith("linux"), "EventFd is supported on Linux")
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    builds = {revision: build_snapshot(getattr(args, revision).resolve(), getattr(args, revision + "_commit"),
                                      revision == "candidate") for revision in ("baseline", "candidate")}
    harness = "benchmarks/source_selection_comparison.cpp"
    require(builds["baseline"]["source_sha256"][harness] == builds["candidate"]["source_sha256"][harness],
            "Baseline and candidate must compile the same comparison adapter source")
    scenarios, requests = plan(settings)
    tools = (Path(__file__), *(source.ROOT / name for name in source.SCRIPT_INPUTS))
    manifest = dict(format=FORMAT, complete=False, options=settings, dependency=ipc.pinned_dependency(), builds=builds,
                    host=dict(label=args.host, platform=platform.platform(), cpu_count=os.cpu_count()),
                    tool_sha256={path.name: sha256(path) for path in tools}, scenarios=scenarios, attempts=requests,
                    raw_sha256={}, failures=[], collection_command=sys.argv,
                    started_utc=datetime.now(timezone.utc).isoformat())
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in requests:
        with tempfile.TemporaryDirectory(prefix="await-attempt-") as temporary:
            directory = Path(temporary)
            write_json(directory / "request.json", request)
            try:
                execute(directory, manifest, request)
                metrics = verify_attempt(directory, manifest, request)
                report = dict(request=request, metrics=metrics)
                reports.append(report)
                with (output / "reports.jsonl").open("a") as stream:
                    stream.write(json.dumps(report, sort_keys=True, allow_nan=False) + "\n")
            except BaseException as failure:
                manifest["failures"].append(dict(request=request, error=repr(failure)))
                (directory / "failure.txt").write_text(repr(failure) + "\n")
                raise
            finally:
                name, digest = source.archive_attempt(directory, output, request["attempt"])
                manifest["raw_sha256"][name] = digest
                write_json(output / "manifest.json", manifest)
        print(f"Retained attempt {request['attempt']}/{len(requests)} {request['case']} {request['wait']} {request['profile']}",
              flush=True)
    require(builds == {revision: build_snapshot(getattr(args, revision).resolve(), getattr(args, revision + "_commit"),
                                                revision == "candidate") for revision in builds}, "Build inputs changed")
    write_json(output / "summary.json", summarize(reports))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="operation", required=True)
    collection = commands.add_parser("collect")
    for revision in ("baseline", "candidate"):
        collection.add_argument("--" + revision, type=Path, required=True)
        collection.add_argument("--" + revision + "-commit", required=True)
    collection.add_argument("--output", type=Path, required=True)
    collection.add_argument("--host", required=True)
    collection.add_argument("--cpus", type=lambda text: [int(cpu) for cpu in text.split(",")])
    collection.add_argument("--eventfd", action="store_true")
    collection.add_argument("--smoke", action="store_true")
    collection.add_argument("--rounds", type=int, default=6)
    commands.add_parser("verify").add_argument("output", type=Path)
    figure = commands.add_parser("render")
    figure.add_argument("inputs", type=Path, nargs="+")
    figure.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.operation == "collect":
        collect(args)
    elif args.operation == "verify":
        verify(args.output)
    else:
        render(args.inputs, args.output)


if __name__ == "__main__":
    main()
