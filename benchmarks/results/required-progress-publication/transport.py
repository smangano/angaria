"""Matched end-to-end native-width progress experiment. Timing units are nanoseconds."""

import argparse
from pathlib import Path
import platform
import shutil
import sys
import traceback

sys.dont_write_bytecode = True
STUDY = Path(__file__).resolve().parent
sys.path.insert(0, str(STUDY.parent / "receipt-page-experiment"))
import paired

overhead = paired.overhead
loss = paired.loss
read, write, require = paired.read, paired.write, paired.require
FORMAT = "angaria-required-progress-transport-v1"
ARMS = ("baseline", "candidate")


def plan(settings):
    require(
        settings["rounds"] == 6 and settings["messages"] == 65536 and settings["warmup"] == 512,
        "Changed exposure or pair count",
    )
    fixed, mixed = (settings[name + "_interval_ns"] for name in ("fixed", "mixed"))
    require(
        all(type(v) is int and 0 < v <= 60000000000 // 65536 for v in (fixed, mixed)),
        "Paced schedule exceeds worker deadline",
    )
    cores = settings["cpu_pair"]
    require(
        cores is None or (len(cores) == len(set(cores)) == 2 and all(type(c) is int and c >= 0 for c in cores)),
        "Invalid CPU pair",
    )
    cells = [
        ("aa", "fixed-64", "recover-required", 0),
        ("ab", "fixed-64", "recover-required", 0),
        ("ab", "mixed-64-to-1024", "recover-required", 0),
        ("ab", "fixed-64", "recover-required", fixed),
        ("ab", "mixed-64-to-1024", "recover-required", mixed),
        ("ab", "fixed-64", "recover-none", 0),
    ]
    result = []
    for rotation in range(settings["rounds"]):
        for offset in range(len(cells)):
            index = (rotation + offset) % len(cells)
            cohort, case, profile, interval = cells[index]
            arms = ARMS if (index + rotation) % 2 == 0 else ARMS[::-1]
            for arm in arms:
                result.append(
                    dict(
                        attempt=len(result) + 1,
                        round=rotation + 1,
                        cohort=cohort,
                        arm=arm,
                        binary_arm="baseline" if cohort == "aa" else arm,
                        case=case,
                        profile=profile,
                        credit=64,
                        interval_ns=interval,
                        payload_work="precomputed",
                        start_wait="spin",
                    )
                )
    return result


def freeze(binary, dest):
    info = paired.build_info(binary, dest)
    shutil.copyfile(binary, dest / "angaria_loss_comparison")
    for target in ("angaria", "angaria_loss_comparison"):
        name = target + ".link.txt"
        shutil.copyfile(binary.parent / "CMakeFiles" / (target + ".dir") / "link.txt", dest / name)
        info["evidence_sha256"][name] = loss.sha256(dest / name)
    return info


def check_builds(root, manifest):
    require(manifest["format"] == FORMAT and manifest["system"] in ("Darwin", "Linux"), "Unknown study/host")
    baseline, candidate = (manifest["builds"][k] for k in ARMS)
    for key in ("version", "flags", "compiler", "build_type"):
        require(baseline[key] == candidate[key], "Different build option: " + key)
    require(
        baseline["build_type"] == "Release" and baseline["binary_sha256"] != candidate["binary_sha256"],
        "Expected distinct ordinary Release binaries",
    )
    for arm, build in manifest["builds"].items():
        dest = root / arm
        require(loss.sha256(dest / "angaria_loss_comparison") == build["binary_sha256"], "Executable hash changed")
        require(Path(build["binary"]).parent.name == arm, "Mislabeled executable")
        for name, expected in build["evidence_sha256"].items():
            require(
                Path(name).name == name and loss.sha256(dest / name) == expected, "Build evidence changed: " + name
            )
        require(
            build["source_files"]
            == {
                name: loss.sha256(dest / Path(name).name)
                for name in ("src/recorded_progress.cpp", "benchmarks/loss_comparison.cpp")
            },
            "Source hashes changed",
        )
        cache = loss.provenance.cache_values(dest / "CMakeCache.txt")
        require(cache.get("ANGARIA_ENABLE_DIAGNOSTICS") == "OFF", "Timing worker has diagnostics")
    require(
        baseline["source_files"]["benchmarks/loss_comparison.cpp"]
        == candidate["source_files"]["benchmarks/loss_comparison.cpp"]
        and baseline["source_files"]["src/recorded_progress.cpp"]
        != candidate["source_files"]["src/recorded_progress.cpp"],
        "Worker or runtime source control differs",
    )
    require(
        all(
            (root / "baseline" / name).read_bytes() == (root / "candidate" / name).read_bytes()
            for name in ("angaria.link.txt", "angaria_loss_comparison.link.txt")
        ),
        "Link commands differ",
    )


def analyze(root, manifest, trial):
    build = manifest["builds"][trial["binary_arm"]]
    directory = overhead.attempt_dir(root, trial)
    require(
        read(directory / "request.json") == trial and not (directory / "failure.txt").exists(),
        "Changed or failed trial",
    )
    return overhead.analyze(
        directory, dict(settings=manifest["settings"], version=build["version"], binary=build["binary"]), trial
    )


def collect(opts):
    root = opts.output.resolve()
    settings = dict(
        rounds=6,
        messages=65536,
        warmup=512,
        fixed_interval_ns=opts.fixed_interval_ns,
        mixed_interval_ns=opts.mixed_interval_ns,
        cpu_pair=opts.cpu_pair,
    )
    trials = plan(settings)
    root.mkdir()
    builds = {arm: freeze(getattr(opts, arm).resolve(strict=True), root / arm) for arm in ARMS}
    manifest = dict(
        format=FORMAT, system=platform.system(), host_label=opts.host_label, settings=settings, builds=builds
    )
    write(root / "manifest.json", manifest)
    check_builds(root, manifest)
    reports = []
    for trial in trials:
        d = overhead.attempt_dir(root, trial)
        d.mkdir()
        write(d / "request.json", trial)
        try:
            binary = Path(builds[trial["binary_arm"]]["binary"])
            loss.execute(binary, trial, overhead.workload(settings, trial), d, 95, 100, opts.cpu_pair)
            reports.append(analyze(root, manifest, trial))
        except BaseException:
            (d / "failure.txt").write_text(traceback.format_exc())
            raise
        print(d.name, trial["cohort"], trial["arm"], flush=True)
    write(root / "summary.json", reports)


def verify(root):
    manifest = read(root / "manifest.json")
    check_builds(root, manifest)
    trials = plan(manifest["settings"])
    require(set(root.glob("attempt-*")) == {overhead.attempt_dir(root, t) for t in trials}, "Trial set differs")
    reports = [analyze(root, manifest, t) for t in trials]
    require(read(root / "summary.json") == reports, "Stored aggregate differs from restored raw evidence")
    print("Verified", len(reports), "trials and", sum(r["delivered"] for r in reports), "measured deliveries")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    cmd = parser.add_subparsers(dest="action", required=True)
    c = cmd.add_parser("collect")
    for name in ("baseline", "candidate", "output"):
        c.add_argument(name, type=Path)
    c.add_argument("--host-label", required=True)
    for shape in ("fixed", "mixed"):
        c.add_argument("--" + shape + "-interval-ns", type=int, required=True)
    c.add_argument("--cpu-pair", type=int, nargs=2)
    cmd.add_parser("verify").add_argument("output", type=Path)
    options = parser.parse_args()
    if options.action == "collect":
        collect(options)
    else:
        verify(options.output)
