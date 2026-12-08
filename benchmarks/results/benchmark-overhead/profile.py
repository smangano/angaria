"""Profile both warmed loss-comparison actors in separate stat and record trials."""
import argparse
from collections import Counter
import json
import os
import re
from pathlib import Path
import select
import shutil
import signal
import struct
import subprocess
import sys

BENCH = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(BENCH))
import loss_study as study

ROLES = ("producer", "consumer")
EVENTS = ("cycles:u", "instructions:u", "branches:u", "branch-misses:u")
CACHE_EVENTS = ("l1d_cache_refill:u", "l1d_tlb_refill:u", "ll_cache_miss_rd:u", "minor-faults:u", "major-faults:u")
require = study.require


def save(path, data):
    path.write_text(json.dumps(data, indent=2, sort_keys=True) + "\n")


def read(path):
    return json.loads(path.read_text())


class MeasuredWorkers(study.source.Workers):
    def __init__(self, directory, timeout):
        super().__init__(directory, timeout)
        self.attached = []
        self.attached_fds = []

    def events(self, expected):
        result = super().events(expected)
        phase = expected["producer"]
        if phase in ("WARM", "DONE") and read(self.directory / "trial.json")["kind"] == "cache":
            for role in ROLES:
                stat = Path(f"/proc/{result[role]['pid']}/stat").read_text()
                (self.directory / f"{role}.{phase}.procstat").write_text(stat)
        if phase == "WARM":
            for role in ROLES:
                self.attach(role, result[role]["pid"])
        elif phase == "DONE":
            self.stop_profilers()
        return result

    def attach(self, role, pid):
        kind = read(self.directory / "trial.json")["kind"]
        dest = self.directory / role
        if kind in ("stat", "cache"):
            events = CACHE_EVENTS if kind == "cache" else EVENTS
            args = ["perf", "stat", "-x", ";", "-e", ",".join(events), "-o", str(dest.with_suffix(".stat"))]
        else:
            args = ["perf", "record", "-e", "cycles:u", "-c", "50000", "--call-graph", "fp",
                    "-o", str(dest.with_suffix(".data"))]
        command_r, command_w = os.pipe()
        ack_r, ack_w = os.pipe()
        args += ["-p", str(pid), "-D", "-1", "--control", f"fd:{command_r},{ack_w}"]
        save(dest.with_suffix(".perf-command.json"), args)
        try:
            with dest.with_suffix(".perf-stderr").open("wb") as err:
                process = subprocess.Popen(args, pass_fds=(command_r, ack_w), stderr=err, stdout=err)
            self.attached.append((role, process))
            os.close(ack_w)
            ack_w = None
            os.write(command_w, b"enable\n")
            require(select.select([ack_r], [], [], 10)[0] and os.read(ack_r, 64).strip(b"\0\n") == b"ack",
                    "perf enable was not acknowledged for " + role)
            self.record(dict(kind="perf-enabled", worker=role, pid=pid, observed_ns=study.ipc.clock_ns()))
        finally:
            for fd in (command_r, ack_w, ack_r):
                if fd is not None:
                    os.close(fd)
            # Keep the control writer open until perf exits.
            self.attached_fds.append(command_w)

    def stop_profilers(self):
        for role, process in self.attached:
            process.send_signal(signal.SIGINT)
        for role, process in self.attached:
            code = process.wait(timeout=15)
            self.record(dict(kind="perf-stopped", worker=role, code=code, observed_ns=study.ipc.clock_ns()))
            require(code in (0, -signal.SIGINT, 130), "perf exit status " + str(code))
        self.attached.clear()

    def close(self):
        try:
            for _, process in self.attached:
                if process.poll() is None:
                    process.kill()
                process.wait()
            for fd in self.attached_fds:
                os.close(fd)
        finally:
            super().close()


def capture(directory, name, argv):
    with (directory / name).open("wb") as out, (directory / (name + ".stderr")).open("wb") as err:
        subprocess.run(argv, stdout=out, stderr=err, check=True)


def collect(opts):
    binary = opts.binary.resolve(strict=True)
    version = (binary.parent / "VERSION").read_text().strip()
    require(opts.version is None or opts.version == version, "Requested version differs from the profile build")
    root = opts.directory.resolve()
    root.mkdir()
    save(root / "plan.json", dict(kinds=opts.kinds, messages=opts.messages, cpus=opts.cpus, version=version))
    shutil.copy2(binary, root / binary.name)
    shutil.copy2(BENCH / "loss_comparison.cpp", root)
    shutil.copy2(binary.parent / "CMakeFiles/angaria_loss_comparison.dir/flags.make", root)
    capture(root, "elf.txt", ["readelf", "-n", str(binary)])
    capture(root, "perf-version.txt", ["perf", "version"])
    for kind in opts.kinds:
        for profile in ("recover-none", "recover-required"):
            for shape, size, schedule in (("fixed-64", 64, None), ("mixed", 1024, "mixed")):
                for mode in ("legacy", "precomputed"):
                    case = dict(inputs=1, messages=opts.messages, warmup=512, consumer_delay_ms=0,
                                ring_slots=64, payload_bytes=size, payload_work=mode, budget_ms=90000)
                    if schedule:
                        case["payload_schedule"] = schedule
                    path = root / "-".join([kind, profile, shape, mode])
                    path.mkdir()
                    save(path / "trial.json", dict(kind=kind, profile=profile, case=case, version=version))
                    study.execute(binary, dict(profile=profile), case, path, 120, 2, opts.cpus,
                                  worker_factory=MeasuredWorkers)
                    if kind == "record":
                        for role in ROLES:
                            data = str(path / (role + ".data"))
                            capture(path, role + ".buildids", ["perf", "buildid-list", "-i", data])
                            capture(path, role + ".stacks", ["perf", "script", "-i", data, "-F", "ip,sym,dso"])
                    print(path.name, flush=True)
    verify(root, write=True)


def stack_counts(path, binary_name):
    blocks = path.read_text().strip().split("\n\n")
    leaves = Counter()
    inclusive = Counter()
    callers = 0
    for block in blocks:
        frames = [line.strip() for line in block.splitlines() if line.strip()]
        fields = frames[0].split(None, 1)
        require(len(fields) == 2, "Missing sampled symbol")
        leaves[fields[1].rsplit(" (", 1)[0].split("+0x")[0]] += 1
        symbols = {frame.strip().split(None, 1)[1].rsplit(" (", 1)[0] for frame in frames}
        inclusive.update(sorted(symbols))
        callers += int(len(frames) > 1 and any(binary_name in line for line in frames))
    require(len(blocks) >= 500 and callers >= len(blocks) // 2, "Insufficient samples or symbolized worker stacks")
    return dict(samples=len(blocks), worker_callchains=callers, top_leaf=leaves.most_common(12),
                top_inclusive=inclusive.most_common(24))


def same_command(argv, expected):
    return (len(argv) == len(expected) and argv[0] == expected[0] and
            sorted(zip(argv[1::2], argv[2::2])) == sorted(zip(expected[1::2], expected[2::2])))


def verify(root, write=False):
    rows = {}
    plan = read(root / "plan.json")
    require(plan["messages"] > 0 and len(set(plan["cpus"])) == 2, "Invalid coordinated profile plan")
    elf_id = (root / "elf.txt").read_text().split("Build ID: ")[1].split()[0]
    for path in sorted(root.glob("*/trial.json")):
        trial, directory = read(path), path.parent
        profile, case = trial["profile"], trial["case"]
        shape = "mixed" if case.get("payload_schedule") == "mixed" else "fixed-64"
        require(directory.name == "-".join((trial["kind"], profile, shape, case["payload_work"]))
                and case["messages"] == plan["messages"] and trial["version"] == plan["version"],
                "Trial label or planned population differs")
        setup = read(directory / "setup.command.json")
        session = Path(setup[setup.index("--directory") + 1])
        require(same_command(setup, study.command(setup[0], "setup", profile, case, session)), "Setup command differs")
        require(read(directory / "affinity.json")["requested"] == plan["cpus"], "CPU pair changed")
        checked = study.validate_attempt(directory, dict(profile=profile), case, trial["version"])
        n = checked["delivered"]
        require(n == case["messages"] and checked["lost"] == 0, "Incomplete measurement")
        control = [json.loads(line) for line in (directory / "control.jsonl").read_text().splitlines()]
        result = {}
        for role in ROLES:
            items = [row for row in control if row["worker"] == role]
            worker_cmd = read(directory / (role + ".command.json"))
            argv_tail = study.command(setup[0], role, profile, case, session, Path(worker_cmd[-1]))
            require(Path(worker_cmd[-1]).name == role + ".bin" and same_command(worker_cmd[3:], argv_tail)
                    and worker_cmd == items[0]["argv"], "Worker command differs from cell")
            events = {r["value"]["event"]: i for i, r in enumerate(items) if r["kind"] == "event"}
            kinds = [r["kind"] for r in items]
            commands = {r["value"].split()[0]: i for i, r in enumerate(items) if r["kind"] == "command"}
            require(events["WARM"] < kinds.index("perf-enabled") < commands["START"] < events["DONE"]
                    < kinds.index("perf-stopped") < commands["FINISH"], "Wrong profiling window")
            argv = read(directory / (role + ".perf-command.json"))
            require(argv[:2] == ["perf", "stat" if trial["kind"] == "cache" else trial["kind"]] and argv[argv.index("-D") + 1] == "-1"
                    and "--control" in argv, "Missing gated profiler")
            require(int(argv[argv.index("-p") + 1]) == items[0]["pid"], "Wrong perf actor")
            if trial["kind"] in ("stat", "cache"):
                events = CACHE_EVENTS if trial["kind"] == "cache" else EVENTS
                require(argv[argv.index("-e") + 1] == ",".join(events), "Counter event selection changed")
                values = {}
                for line in (directory / (role + ".stat")).read_text().splitlines():
                    cells = line.split(";")
                    if len(cells) > 4 and cells[2] in events:
                        require(cells[2] not in values and 95 <= float(cells[4]) <= 100,
                                "Repeated or significantly multiplexed event")
                        if cells[0] == "<not supported>" and cells[2] == "branches:u":
                            values[cells[2]] = None
                        else:
                            require(int(cells[0]) >= 0 and int(cells[3]) > 0, "Invalid counter value or running time")
                            values[cells[2]] = int(cells[0]) / n
                require(set(values) == set(events), "Missing hardware counters")
                if trial["kind"] == "cache":
                    counters = []
                    for phase in ("WARM", "DONE"):
                        stat = (directory / f"{role}.{phase}.procstat").read_text()
                        require(int(stat.split(" ", 1)[0]) == items[0]["pid"], "Wrong task fault snapshot")
                        fields = stat.rsplit(") ", 1)[1].split()
                        counters.append((int(fields[7]), int(fields[9])))  # proc_pid_stat fields 10 and 12.
                    for i, name in enumerate(("minor_faults_proc", "major_faults_proc")):
                        delta = counters[1][i] - counters[0][i]
                        require(delta >= 0, "Fault counter decreased across measurement")
                        values[name] = delta / n
                        perf_name = ("minor-faults:u", "major-faults:u")[i]
                        require(values[name] == values[perf_name], "perf and process fault deltas disagree")
                result[role] = values
            else:
                require(argv[argv.index("-e") + 1] == "cycles:u" and argv[argv.index("-c") + 1] == "50000"
                        and argv[argv.index("--call-graph") + 1] == "fp", "Sampling configuration changed")
                ids = (directory / (role + ".buildids")).read_text().splitlines()
                require(any(line.split()[0] == elf_id and line.endswith("/angaria_loss_comparison") for line in ids),
                        "Worker build ID mismatch")
                result[role] = stack_counts(directory / (role + ".stacks"), "angaria_loss_comparison")
                captured = (directory / (role + ".perf-stderr")).read_text()
                count = re.search(r"\((\d+) samples\)", captured)
                require(count and int(count.group(1)) == result[role]["samples"], "Decoded sampling count differs")
        rows[directory.name] = dict(completed=n, roles=result)
    kinds = plan["kinds"]
    expected = {"-".join([kind, policy, workload, mode]) for kind in kinds
                for policy in ("recover-none", "recover-required") for workload in ("fixed-64", "mixed")
                for mode in ("legacy", "precomputed")}
    require(rows and rows.keys() == expected, "Incomplete profile matrix")
    hashes = {str(p.relative_to(root)): study.sha256(p) for p in sorted(root.rglob("*")) if p.is_file()
              and p not in (root / "checksums.json", root / "summary.json")}
    if write and not (root / "checksums.json").exists() and not (root / "summary.json").exists():
        save(root / "summary.json", rows)
        save(root / "checksums.json", hashes)
    else:
        require(hashes == read(root / "checksums.json"), "Evidence file set or checksum changed")
        require(json.loads(json.dumps(rows)) == read(root / "summary.json"), "Reconstructed profiles changed")


def executable_mapping(data, binary_name, pid):
    """Read the little-endian PERF_RECORD_MMAP2 entry for this PIE's text mapping."""
    require(data[:8] == b"PERFILE2", "Unexpected perf.data format")
    start, size = struct.unpack_from("<QQ", data, 40)
    offset, end = start, start + size
    require(end <= len(data), "Missing perf.data records")
    while offset < end:
        kind, _, length = struct.unpack_from("<IHH", data, offset)
        require(8 <= length <= end - offset, "Malformed perf.data record")
        if kind == 10:
            owner, _, address, extent, file_offset = struct.unpack_from("<IIQQQ", data, offset + 8)
            name = data[offset + 72:offset + length].split(b"\0", 1)[0]
            if owner == pid and name.endswith(b"/" + binary_name.encode()):
                require(file_offset == 0, "Expected a single offset-zero text mapping")
                return address, address + extent
        offset += length
    raise ValueError("Missing actor executable mapping")


def source_lines(root, symbolizer, output):
    """Resolve sampled worker leaves including inline calls, using the archived matching PIE and DWARF."""
    binary = root / "angaria_loss_comparison"
    rows = {}
    for path in sorted(root.glob("record-*/trial.json")):
        directory = path.parent
        done = read(directory / "done.json")
        actors = {}
        for role in ROLES:
            first, end = executable_mapping((directory / (role + ".data")).read_bytes(), binary.name, done[role]["pid"])
            blocks = (directory / (role + ".stacks")).read_text().strip().split("\n\n")
            weight = Counter()
            for block in blocks:
                leaf = block.strip().splitlines()[0]
                if leaf.endswith("/" + binary.name + ")"):
                    address = int(leaf.split()[0], 16)
                    require(first <= address < end, "Sample falls outside executable mapping")
                    weight[address - first] += 1
            # stdin mode emits one JSON object per address. Batching avoids one DWARF load per sample.
            proc = subprocess.run([symbolizer, "--obj=" + str(binary), "--output-style=JSON"],
                                  input="".join(hex(addr) + "\n" for addr in sorted(weight)),
                                  capture_output=True, text=True, check=True)
            require(not proc.stderr.strip(), "Symbolizer reported diagnostics")
            lines, locations, hashed = proc.stdout.splitlines(), Counter(), 0
            require(len(lines) == len(weight), "Incomplete symbolization")
            for line in lines:
                entry = json.loads(line)
                samples = weight.pop(int(entry["Address"], 16))
                stack = entry["Symbol"]
                hashed += samples * any("angaria::benchmarks::ipc::payload_hash(" in frame["FunctionName"] for frame in stack)
                frame = stack[0]
                filename = frame["FileName"].split("/source/")[-1]
                locations[f"{filename}:{frame['Line']}"] += samples
            require(not weight, "Missing sampled address")
            actors[role] = dict(samples=len(blocks), payload_hash_samples=hashed, top_source_lines=locations.most_common(12))
        rows[directory.name] = actors
    save(output, dict(symbolizer=subprocess.check_output([symbolizer, "--version"], text=True).strip(), cells=rows))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest="action", required=True)
    p = sub.add_parser("collect")
    p.add_argument("binary", type=Path)
    p.add_argument("directory", type=Path)
    p.add_argument("--messages", type=int, default=65536)
    p.add_argument("--cpus", type=int, nargs=2, default=[2, 3])
    p.add_argument("--version", help="Require this framework version in the profile build")
    p.add_argument("--kinds", choices=("stat", "record", "cache"), nargs="+", default=["stat", "record"])
    for action in ("verify", "summarize"):
        sub.add_parser(action).add_argument("directory", type=Path)
    p = sub.add_parser("lines")
    p.add_argument("directory", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--symbolizer", default="llvm-symbolizer")
    args = parser.parse_args()
    if args.action == "collect":
        collect(args)
    elif args.action == "lines":
        source_lines(args.directory, args.symbolizer, args.output)
    else:
        verify(args.directory, write=args.action == "summarize")
