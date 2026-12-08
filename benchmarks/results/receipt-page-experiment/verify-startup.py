"""Verify original startup observations and summarize matched launch-to-READY costs."""
import argparse
import hashlib
import json
from pathlib import Path
from statistics import median


HERE = Path(__file__).resolve().parent
ARMS = ("baseline", "candidate")
MODES = ("recover-required", "recover-none")
PHASES = ("first", "reopen")


def check(condition, detail):
    if not condition:
        raise ValueError(str(detail))


def read(path):
    return json.loads(path.read_bytes())


def transcript(folder, phase, expected, seen):
    lines = (folder / (phase + ".stdout")).read_text().splitlines()
    first, *rest = map(json.loads, lines)
    pid = first.pop("pid")
    check(type(pid) is int and pid > 0 and pid not in seen, (folder, phase, pid))
    seen.add(pid)
    check(first == dict(version="0.10.6", **expected), (folder, phase, first))
    error = {"event": "ERROR", "message": "benchmark: Unexpected loss comparison barrier"}
    check(rest == ([] if phase == "setup" else [error]), (folder, phase, rest))
    check((folder / (phase + ".stderr")).read_bytes() == b"", (folder, phase, "stderr"))


def measurements(row, host, mode):
    progress = row["progress"]
    page = 16384 if host == "mac" else 4096
    start = 8192
    end = start + (33016 * 64 if mode == "recover-required" else 0)
    cut = min(end, start + 1024 * 1024)
    check((progress["start"], progress["end"], progress["bytes"], progress["page_size"])
          == (start, end, end, page), "progress file geometry")
    flags = bytes.fromhex(progress["flags_hex"])
    check(len(flags) == (end + page - 1) // page, "mincore vector length")
    usage = row["ready_usage"]
    data = dict(launch_to_ready_ns=row["ready_ns"], ready_rss_bytes=usage["rss_bytes"],
                peak_rss_bytes=row["peak_rss_bytes"], minor_faults=row["minor"], major_faults=row["major"])
    if host == "neo":
        for k in ("minor", "major"):
            check(0 <= usage[k] <= row[k], "READY faults exceed final faults")
            data["ready_" + k + "_faults"] = usage[k]
    check(all(type(n) is int and n >= 0 for n in data.values()), "invalid process metrics")
    check(min(row["ready_ns"], row["peak_rss_bytes"], usage["rss_bytes"], progress["inode"]) > 0,
          "missing process or file identity")
    for region, low, high in (("prefix", start, cut), ("tail", cut, end)):
        bits = flags[(low + page - 1) // page:high // page]
        resident = sum(b & 1 for b in bits)
        check(progress[region] == dict(pages=len(bits), resident=resident), "mincore " + region)
        data[region + "_full_pages"] = len(bits)
        data[region + "_resident_pages"] = resident
    return data


def cohort(root, host, hashes):
    prov = read(root / "provenance.json")
    check(prov["binaries"] == hashes and hashes["baseline"] != hashes["candidate"], "binary hashes")
    frozen_probe = "7c6f06b15da36071f22cfb8074bef1e55e36ae6efb0b87eabfae9ea1ced61012"
    current_probe = hashlib.sha256((HERE / "startup.py").read_bytes()).hexdigest()
    check(prov["script"] in (frozen_probe, current_probe), "probe hash")
    check(prov["platform"].startswith("macOS-" if host == "mac" else "Linux-"), "host platform")
    _, pair_path, written_root = map(Path, prov["argv"])
    samples, seen, sessions, names = {}, set(), set(), {"provenance.json"}
    if prov["script"] != frozen_probe:
        names.add("controller-exception.log")
        check((root / "controller-exception.log").read_bytes() == b"", "controller exception")
    for n in range(1, 7):
        for i, mode in enumerate(MODES):
            for arm in ARMS:
                name = f"{n:02}-{mode}-{arm}"
                names.add(name)
                folder = root / name
                r = read(folder / "result.json")
                order = list(reversed(ARMS)) if (n - 1 + i) % 2 else list(ARMS)
                check((r["pair"], r["profile"], r["variant"], r["order"]) == (n, mode, arm, order), folder)
                binary, session = Path(r["setup"][0]), Path(r["setup"][4])
                expected_binary = pair_path / arm / "angaria_loss_comparison"
                check(binary.is_absolute() and (binary == expected_binary if pair_path.is_absolute()
                      else binary.is_relative_to("/") and binary.parts[-len(expected_binary.parts):]
                      == expected_binary.parts), binary)
                check(session.parent.parent == written_root and session.name == "session" and
                      session.parent.name.startswith("tmp") and session not in sessions, session)
                sessions.add(session)
                base = [str(binary), "--profile", mode, "--directory", str(session), "--messages", "33000",
                        "--warmup", "0", "--ring-slots", "64", "--role"]
                check(r["setup"] == base + ["setup"], folder)
                check(read(folder / "post-setup-files.json") ==
                      ["claims", "mutation.lock", "session.ang", "text-pools.ang"], folder)
                transcript(folder, "setup", dict(event="SETUP", role="setup"), seen)
                for phase in PHASES:
                    row = r[phase]
                    check(row["argv"] == base + ["consumer", "--output", str(written_root / name / "unused.rows")]
                          and row["exit"] == 1, (folder, phase, "command/exit"))
                    transcript(folder, phase, dict(event="READY", role="consumer", logical_inputs=1), seen)
                    samples[n, mode, arm, phase] = measurements(row, host, mode)
                check(r["first"]["progress"]["inode"] == r["reopen"]["progress"]["inode"], folder)
    check({p.name for p in root.iterdir()} == names, "unexpected or missing startup trials")
    results = {}
    for mode in MODES:
        results[mode] = {}
        for phase in PHASES:
            metrics = {}
            for key in samples[1, mode, ARMS[0], phase]:
                a, b = ([samples[n, mode, arm, phase][key] for n in range(1, 7)] for arm in ARMS)
                delta = [y - x for x, y in zip(a, b)]
                metrics[key] = dict(baseline=median(a), candidate=median(b), paired_delta=median(delta),
                                    paired_delta_range=[min(delta), max(delta)])
            results[mode][phase] = metrics
    return dict(host=prov["host"], platform=prov["platform"], worker_sha256=hashes, sessions=len(sessions),
                observations=2 * len(sessions), profiles=results)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for arg in ("mac_root", "neo_root", "output"):
        parser.add_argument(arg, type=Path)
    args = parser.parse_args()
    identities = read(HERE / "aggregate.json")["hosts"]
    summary = {"definitions": {
        "launch_to_ready": "Parent monotonic time from before launching the standalone consumer to its READY record, including exec, admission and worker allocation.",
        "residency": "The external read-only mincore mapping observes file-cache residency before reading the header. Only pages fully within each region count. Tail residency can include filesystem readahead; these observations do not identify its cause or measure consumer page-table faults.",
        "paired_delta": "Median candidate minus baseline within the six matched pairs. The range gives the smallest and largest within-pair difference.",
        "faults": "wait4 faults are whole-process counts through intentional EOF at READY. ready_*_faults are Linux /proc snapshots while the process waits.",
        "rss": "READY RSS is a live process snapshot. wait4 peak RSS is a lifetime high-water mark and may reflect an earlier phase."}}
    for host, root in (("mac", args.mac_root), ("neo", args.neo_root)):
        summary[host] = cohort(root, host, identities[host]["binary_sha256"])
    args.output.write_text(json.dumps(summary, indent=2) + "\n")
