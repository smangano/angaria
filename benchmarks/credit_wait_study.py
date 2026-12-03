#!/usr/bin/env python3
"""Collect and replay matched bounded producer-credit benchmarks."""

import argparse
from datetime import datetime, timezone
import json
import os
from pathlib import Path
import platform
import re
import statistics
import sys
import tempfile

sys.dont_write_bytecode = True
import credit_wait_tuning as tuning
import endpoint_wait_study as endpoint
import native_wait_qualification as native
import publishing_study as publishing
import run_ipc_comparison as ipc
import source_selection_study as source


FORMAT = "angaria-credit-wait-v1"
DIRECT = "angaria_source_selection_comparison"
PUBLISHING = "angaria_publishing_comparison"
require, load_json, write_json, sha256 = source.require, source.load_json, source.write_json, source.sha256


def plan(options):
    if options.get("native_qualification"):
        return native.plan(options)
    if options.get("tuning"):
        return tuning.plan(options)
    smoke = options["smoke"]
    warmup = 16 if smoke else 1024
    sustained = 64 if smoke else 16384
    direct = dict(inputs=1, layout="distinct", payload_bytes=64, warmup=warmup, budget_ms=60000)
    cases = {
        "stalled-one-credit": ("credit", dict(direct, messages=32 if smoke else 512, ring_slots=1)),
        "sustained-64-credit": ("credit", dict(direct, messages=sustained, ring_slots=64)),
        "ordinary-direct": ("direct", dict(direct, messages=sustained, ring_slots=64)),
        "ordinary-publishing": ("publishing", dict(destinations=2, payload_bytes=64, history=0, warmup=warmup,
                                                  messages=sustained, budget_ms=60000,
                                                  credits=64, pause_at=0, pause_ms=0)),
    }
    credit_lanes = []
    for backend in (("spin", "eventfd") if options["eventfd"] else ("spin",)):
        for profile in ("rr-none", "rr-required"):
            credit_lanes.extend((("baseline", backend, "retry", profile), ("candidate", backend, "retry", profile),
                                 ("candidate", backend, "native", profile)))

    def ordinary(profiles):
        return [(revision, "spin", "immediate", profile)
                for profile in profiles for revision in ("baseline", "candidate")] + [
                    ("candidate", "socket", "immediate", "nanomsg")]

    trials = []
    for index in range(options["rounds"]):
        for case, (kind, _) in (cases.items() if index % 2 == 0 else reversed(tuple(cases.items()))):
            lanes = (credit_lanes if kind == "credit" else ordinary(
                ("rr-none", "rr-required") if kind == "direct" else ("native-none", "native-required")))
            order = lanes if index % 2 == 0 else lanes[::-1]
            offset = (index // 2 + tuple(cases).index(case)) % len(order)
            for position, (revision, backend, method, profile) in enumerate(order[offset:] + order[:offset], 1):
                trials.append(dict(attempt=len(trials) + 1, round=index + 1, position=position, case=case,
                                   revision=revision, backend=backend, method=method, profile=profile))
    return {case: {"kind": kind, "values": value} for case, (kind, value) in cases.items()}, trials


def check_settings(options):
    require(type(options["smoke"]) is bool and type(options["eventfd"]) is bool and
            options["rounds"] in ((1,) if options["smoke"] else (4, 6, 8)), "Invalid study dimensions")
    cpus = options["cpus"]
    require(cpus is None or (len(cpus) == 3 and len(set(cpus)) == 3 and
                            all(type(cpu) is int and cpu >= 0 for cpu in cpus)), "Require three distinct CPU IDs")
    require(not (options.get("native_qualification") and options.get("tuning")), "Select only one study")


def tool_hashes():
    directory = Path(__file__).resolve().parent
    names = {Path(__file__).name, *(Path(name).name for name in source.SCRIPT_INPUTS + publishing.SCRIPT_INPUTS)}
    names.update(Path(module.__file__).name for module in (endpoint, native, tuning))
    return {name: sha256(directory / name) for name in sorted(names)}


def build_snapshot(directory, commit, include_focus=False):
    require(re.fullmatch(r"[0-9a-f]{40}", commit), "Supply a full benchmark commit ID")
    cache = directory / "CMakeCache.txt"
    settings = source.provenance.cache_values(cache)
    require(settings.get("CMAKE_BUILD_TYPE") == "Release" and settings.get("ANGARIA_ENABLE_DIAGNOSTICS") == "OFF" and
            settings.get("ANGARIA_ENABLE_CACHEGRIND") == "OFF", "Require uninstrumented release binaries")
    root = Path(settings["CMAKE_HOME_DIRECTORY"])
    files = [*root.glob("src/*"), *root.glob("include/angaria/**/*"), root / "CMakeLists.txt", root / "VERSION",
             *(root / "benchmarks" / name for name in ("source_selection_comparison.cpp", "publishing_comparison.cpp",
                                                        "ipc_comparison_support.h"))]
    names = (DIRECT, PUBLISHING)
    if include_focus:
        files.append(root / "benchmarks/receive_wait_cost.cpp")
        names += (endpoint.FOCUS,)
    builds = {}
    for name in names:
        executable = directory / name
        target = directory / "CMakeFiles" / (name + ".dir")
        builds[name] = dict(path=str(executable), sha256=sha256(executable),
                            flags_sha256=sha256(target / "flags.make"), link_sha256=sha256(target / "link.txt"))
    return dict(commit=commit, version=(root / "VERSION").read_text().strip(), cache_sha256=sha256(cache),
                source_sha256={str(path.relative_to(root)): sha256(path) for path in sorted(files) if path.is_file()},
                binaries=builds)


def workload(manifest, request):
    planned = manifest["cases"][request["case"]]
    kind = planned["kind"]
    case = planned["values"]
    options = manifest["options"]
    cpus = options["cpus"]
    binary_name = PUBLISHING if kind == "publishing" else DIRECT
    if kind == "credit":
        case = dict(case, receive_wait=request["backend"], burst_gap_us=case.get("burst_gap_us", 0),
                    burst_messages=case.get("burst_messages", 8), send_wait=request["method"],
                    receive_stall_us=case.get("receive_stall_us", 2000 if case["ring_slots"] == 1 else 0))
    elif kind.endswith("-idle"):
        case = dict(case, receive_wait=request["backend"], burst_gap_us=0, burst_messages=8)
    if kind != "publishing" and cpus is not None:
        cpus = {"producer-0": cpus[0], "consumer": cpus[1]}
    build = manifest["builds"][request["revision"]]
    return kind, case, cpus, build["binaries"][binary_name]["path"], build["version"]


def focus_command(manifest, request, kind, session, cpus):
    executable = manifest["builds"][request["revision"]]["binaries"][endpoint.FOCUS]["path"]
    idle, cancel = endpoint.focus_counts(manifest)
    args = [executable, str(session), str(idle), str(cancel)]
    if kind == "producer-idle":
        args.append("producer")
    cpu = cpus["producer-0" if kind == "producer-idle" else "consumer"] if cpus else None
    return source.with_affinity(args, cpu)


def execute(directory, manifest, request):
    kind, case, cpus, binary, _ = workload(manifest, request)
    if kind.endswith("-idle"):
        with tempfile.TemporaryDirectory(prefix="awfocus-", dir="/tmp") as temporary:
            session = Path(temporary) / "s"
            setup = source.command(binary, "setup", request["profile"], case, session)
            endpoint.recorded_command(directory, "setup", setup, 20)
            endpoint.recorded_command(directory, "focus", focus_command(manifest, request, kind, session, cpus), 20)
        return
    runner = publishing if kind == "publishing" else source
    runner.execute(binary, request, case, directory, 120, 50, cpus)


def verify_attempt(directory, manifest, request):
    kind, case, cpus, binary, version = workload(manifest, request)
    if kind.endswith("-idle"):
        setup = load_json((directory / "setup.command.json").read_text())
        session = setup[setup.index("--directory") + 1]
        require(setup == source.command(binary, "setup", request["profile"], case, session), "Focus setup command differs")
        event = load_json((directory / "setup.stdout.txt").read_text())
        require(event["event"] == "SETUP" and event["version"] == version and
                all(event[name] == value for name, value in case.items()), "Focus setup runtime or workload differs")
        require(load_json((directory / "focus.command.json").read_text()) ==
                focus_command(manifest, request, kind, session, cpus), "Focus worker command differs")
        require(all((directory / (name + ".stderr.txt")).stat().st_size == 0 for name in ("setup", "focus")),
                "Successful focus worker emitted stderr")
        return endpoint.read_focus_samples(directory, *endpoint.focus_counts(manifest))
    if kind == "publishing":
        require(load_json((directory / "setup.command.json").read_text())[0] == binary,
                "Publishing setup differs from the frozen benchmark binary")
        report = publishing.validate_attempt(directory, request, case, version, cpus)
        return dict(verified_messages=report["verified_logical"], verified_routes=report["verified_deliveries"],
                    completed_messages_per_second=report.get("acknowledged_logical_per_second",
                                                             report["verified_logical_per_second"]),
                    delivery_p99_ns=report["delivery_to_last"].get("p99_ns"),
                    acknowledgment_p99_ns=report.get("ack_to_last", {}).get("p99_ns"))
    report = source.validate_attempt(directory, request, case, version, manifest["dependency"], cpus, binary)
    observation = report["per_input"][0]
    done = load_json((directory / "actors.json").read_text())["done"]
    producer = done["producer-0"]
    metrics = dict(verified_messages=report["delivered"], completed_messages_per_second=report["completed_per_second"],
                   delivery_p99_ns=observation["delivery"]["p99_ns"],
                   acknowledgment_p99_ns=observation.get("acknowledgment", {}).get("p99_ns"),
                   producer_cpu_pct=process_cpu_pct(producer))
    if kind == "credit":
        credit = report["credit_wait"]
        metrics.update(proven_credit_waits=credit["proven_credit_waits"],
                       application_queue_full_retries=credit["application_queue_full_retries"],
                       credit_to_accept_lower_p99_ns=credit["credit_to_accept_lower"].get("p99_ns"),
                       credit_to_accept_upper_p99_ns=credit["credit_to_accept_upper"].get("p99_ns"))
    if manifest["options"].get("native_qualification"):
        metrics["consumer_cpu_pct"] = process_cpu_pct(done["consumer"])
        if case.get("burst_gap_us"):
            metrics.update(native.first_of_burst_metrics(directory, case))
    if manifest["options"].get("tuning"):
        metrics.update(tuning.producer_metrics(directory, case, producer))
    return metrics


def process_cpu_pct(done):
    return 100 * (done["user_ns"] + done["system_ns"]) / (done["phase_end_ns"] - done["phase_start_ns"])


def lane_name(request):
    return " ".join(request[field] for field in ("revision", "backend", "method", "profile"))


def spread(values):
    return dict(median=statistics.median(values), min=min(values), max=max(values))


def summarize(reports, native_qualification=False):
    grouped = {}
    for report in reports:
        request = report["request"]
        grouped.setdefault(request["case"], {}).setdefault(lane_name(request), {})[request["round"]] = report["metrics"]
    summary = {}
    for case, lanes in grouped.items():
        summary[case] = {}
        for lane, rounds in lanes.items():
            revision, backend, method, profile = lane.split()
            control = ""
            if revision == "candidate":
                control = (f"candidate {backend} retry {profile}" if method == "native" and not native_qualification else
                           f"baseline {backend} {method} {profile}")
            repetitions = list(rounds.values())
            result = {}
            for field in repetitions[0]:
                values = [row[field] for row in repetitions if row[field] is not None]
                if values:
                    result[field] = spread(values)
            if control in lanes:
                paired = {}
                for field in ("completed_messages_per_second", "delivery_p99_ns", "acknowledgment_p99_ns",
                              "producer_cpu_pct", "credit_to_accept_upper_p99_ns", "consumer_cpu_pct",
                              "idle_cpu_pct", "deadline_overshoot_p99_ns", "stop_to_return_p99_ns",
                              "first_of_burst_delivery_p99_ns"):
                    pairs = [(row.get(field), lanes[control][round_number].get(field))
                             for round_number, row in rounds.items()]
                    deltas = [100 * (candidate / baseline - 1) for candidate, baseline in pairs
                              if candidate is not None and baseline]
                    if deltas:
                        paired[field] = spread(deltas)
                result["comparison"] = dict(control=control, paired_change_percent=paired)
            summary[case][lane] = result
    return summary


def verify(output):
    manifest = load_json((output / "manifest.json").read_text())
    check_settings(manifest["options"])
    cases, requests = plan(manifest["options"])
    require(manifest["format"] == FORMAT and manifest["complete"] and not manifest["failures"] and
            manifest["cases"] == cases and manifest["attempts"] == requests and manifest["tool_sha256"] == tool_hashes(),
            "Incomplete, mismatched or modified credit study")
    # JSON serialization sorts keys. Recreate the original argument order
    # before matching each actor's retained command vector.
    manifest["cases"] = cases
    names = {f"raw/attempt-{request['attempt']:04d}.tar.gz" for request in requests}
    require(names == set(manifest["raw_sha256"]) == {str(path.relative_to(output)) for path in (output / "raw").iterdir()},
            "Missing or extra original benchmark attempts")
    reports = []
    for request in requests:
        name = f"raw/attempt-{request['attempt']:04d}.tar.gz"
        archive = output / name
        require(sha256(archive) == manifest["raw_sha256"][name], "Raw attempt checksum failed")
        with tempfile.TemporaryDirectory(prefix="acredit-replay-") as temporary:
            directory = Path(temporary)
            source.extract_attempt(archive, directory)
            require(load_json((directory / "request.json").read_text()) == request, "Attempt identity changed")
            reports.append(dict(request=request, metrics=verify_attempt(directory, manifest, request)))
    require(reports == [load_json(line) for line in (output / "reports.jsonl").read_text().splitlines()],
            "Reconstructed measurements differ from the retained results")
    summary = summarize(reports, manifest["options"].get("native_qualification", False))
    require(summary == load_json((output / "summary.json").read_text()), "Reconstructed summary differs")
    print(f"Verified {len(reports)} original credit-wait attempts")
    return manifest["host"]["label"], summary


def collect(args):
    options = dict(smoke=args.smoke, rounds=1 if args.smoke else args.rounds, eventfd=args.eventfd, cpus=args.cpus)
    if args.tuning:
        options["tuning"] = True
    if args.native_qualification:
        options["native_qualification"] = True
    check_settings(options)
    require(sys.platform.startswith("linux") or (not args.eventfd and args.cpus is None), "EventFd and pinning require Linux")
    output = args.output.resolve()
    output.mkdir(parents=True)
    (output / "raw").mkdir()
    def snapshots():
        return {revision: build_snapshot(getattr(args, revision).resolve(), getattr(args, revision + "_commit"),
                                         args.native_qualification)
                for revision in ("baseline", "candidate")}
    builds = snapshots()
    matched = ("source_selection_comparison.cpp", "publishing_comparison.cpp", "ipc_comparison_support.h")
    if args.native_qualification:
        matched += ("receive_wait_cost.cpp",)
    for name in matched:
        require(builds["baseline"]["source_sha256"]["benchmarks/" + name] ==
                builds["candidate"]["source_sha256"]["benchmarks/" + name], "Compared revisions must use the same adapter")
    cases, requests = plan(options)
    manifest = dict(format=FORMAT, complete=False, options=options, dependency=ipc.pinned_dependency(),
                    host=dict(label=args.host, platform=platform.platform(), cpu_count=os.cpu_count()),
                    builds=builds, tool_sha256=tool_hashes(), cases=cases, attempts=requests, raw_sha256={}, failures=[],
                    collection_command=sys.argv, started_utc=datetime.now(timezone.utc).isoformat())
    write_json(output / "manifest.json", manifest)
    reports = []
    for request in requests:
        with tempfile.TemporaryDirectory(prefix="acredit-run-") as temporary:
            directory = Path(temporary)
            write_json(directory / "request.json", request)
            try:
                execute(directory, manifest, request)
                report = dict(request=request, metrics=verify_attempt(directory, manifest, request))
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
        print(f"Retained attempt {request['attempt']}/{len(requests)} {request['case']} {lane_name(request)}", flush=True)
    require(builds == snapshots() and manifest["tool_sha256"] == tool_hashes(), "Benchmark inputs changed during collection")
    write_json(output / "summary.json", summarize(reports, args.native_qualification))
    manifest["complete"] = True
    manifest["completed_utc"] = datetime.now(timezone.utc).isoformat()
    write_json(output / "manifest.json", manifest)


def render(inputs, output):
    observations = [verify(directory) for directory in inputs]
    import matplotlib
    matplotlib.use("Agg")
    import matplotlib.pyplot as plt

    fields = (("stalled-one-credit", "producer_cpu_pct", "Stalled producer CPU (%)", 1),
              ("stalled-one-credit", "credit_to_accept_upper_p99_ns", "Credit-to-accept p99 upper bound (µs)", 1000),
              ("sustained-64-credit", "completed_messages_per_second", "Sustained throughput (k messages/s)", 1000))
    colors = {"rr-none": "#15735E", "rr-required": "#176DB2"}
    modes = (("spin", "retry", "Spin retry", ""), ("spin", "native", "Spin wait", "///"),
             ("eventfd", "retry", "EventFd retry", "xx"), ("eventfd", "native", "EventFd wait", "."))
    figure, axes = plt.subplots(len(observations), len(fields), squeeze=False, figsize=(16, 4.5 * len(observations)),
                              layout="constrained")
    for row, (host, summary) in enumerate(observations):
        for axis, (case, metric, title, divisor) in zip(axes[row], fields):
            lanes = summary[case]
            labels = []
            for backend, method, label, hatch in modes:
                for profile, color in colors.items():
                    lane = lanes.get(f"candidate {backend} {method} {profile}", {})
                    if metric not in lane:
                        continue
                    value = lane[metric]
                    median = value["median"] / divisor
                    extent = [[median - value["min"] / divisor], [value["max"] / divisor - median]]
                    axis.bar(len(labels), median, yerr=extent, capsize=2, color=color, edgecolor="#25343d", hatch=hatch)
                    labels.append(label + "\n" + profile.removeprefix("rr-").title())
            axis.set_xticks(range(len(labels)), labels, rotation=25, ha="right")
            axis.set_title(f"{host} · {title}")
            axis.grid(axis="y", alpha=.25)
    figure.suptitle("Step 7.5 · 64-byte recorded Queue credit\nMedians and full run ranges")
    figure.savefig(output, dpi=150)
    plt.close(figure)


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
    profiles = collection.add_mutually_exclusive_group()
    profiles.add_argument("--tuning", action="store_true")
    profiles.add_argument("--native-qualification", action="store_true")
    collection.add_argument("--smoke", action="store_true")
    collection.add_argument("--rounds", type=int, default=6)
    commands.add_parser("verify").add_argument("output", type=Path)
    plot = commands.add_parser("render")
    plot.add_argument("inputs", type=Path, nargs="+")
    plot.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if args.operation == "collect":
        collect(args)
    elif args.operation == "verify":
        verify(args.output)
    else:
        render(args.inputs, args.output)


if __name__ == "__main__":
    main()
