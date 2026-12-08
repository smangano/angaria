"""Attribute archived Neo user cycle samples to issue, acknowledge, and nested publication work."""

import argparse
from collections import Counter
import importlib.util
import json
from pathlib import Path
import subprocess
import re

STUDY = Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("overhead_profile", STUDY.parent / "benchmark-overhead/profile.py")
profiles = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profiles)
require = profiles.require
PHASES = ("issue", "acknowledge")
SITES = ("encode_image", "install", "publish")


def digest(path):
    return profiles.study.sha256(path)


def decoded_stacks(path):
    stacks = []
    for block in path.read_text().strip().split("\n\n"):
        frames = []
        for line in block.strip().splitlines():
            address, rest = line.strip().split(None, 1)
            symbol, dso = rest.rsplit(" (", 1)
            frames.append((int(address, 16), symbol, dso.removesuffix(")")))
        stacks.append(frames)
    return stacks


def symbolize(executable, addrs, tool):
    result = subprocess.run(
        [tool, "--obj=" + str(executable), "--output-style=JSON"],
        input="".join(hex(addr) + "\n" for addr in sorted(addrs)),
        capture_output=True,
        text=True,
        check=True,
    )
    require(not result.stderr.strip(), "DWARF symbolizer reported diagnostics")
    values = [json.loads(line) for line in result.stdout.splitlines()]
    decoded = {int(value["Address"], 16): value["Symbol"] for value in values}
    require(decoded.keys() == addrs, "Incomplete DWARF output")
    return decoded


def disassembly(executable, offsets, objdump):
    top = offsets.most_common(16)
    if not top:
        return []
    start, end = min(addr for addr, _ in top), max(addr for addr, _ in top) + 4
    output = subprocess.check_output(
        [objdump, "-d", "--start-address=" + hex(start), "--stop-address=" + hex(end), str(executable)], text=True
    )
    instructions = {}
    for line in output.splitlines():
        match = re.match(r"^\s*([0-9a-f]+):\s+([0-9a-f]{8})\s+(.*)", line)
        if match:
            instructions[int(match[1], 16)] = (match[2], " ".join(match[3].split()).split(" <")[0])
    require(all(addr in instructions for addr, _ in top), "Missing sampled instruction")
    return [
        dict(offset=hex(addr), samples=n, word=instructions[addr][0], assembly=instructions[addr][1])
        for addr, n in top
    ]


def attr_cell(path, exe, elf_id, tool, objdump, completed):
    pid = profiles.read(path / "done.json")["consumer"]["pid"]
    data = (path / "consumer.data").read_bytes()
    require(elf_id in data, "Missing original ELF build ID in raw trace")
    low, high = profiles.executable_mapping(data, exe.name, pid)
    stacks = decoded_stacks(path / "consumer.stacks")
    worker = lambda frame: Path(frame[2]).name == exe.name
    addrs = {frame[0] - low for stack in stacks for frame in stack if worker(frame)}
    require(all(0 <= addr < high - low for addr in addrs), "Frame outside actor text mapping")
    debug = symbolize(exe, addrs, tool)
    counts = Counter()
    unknown_leaf = Counter()
    api = Counter()
    encoder_pcs = Counter()
    period = 50000
    inclusive = {phase: Counter() for phase in PHASES}
    exclusive = {phase: Counter() for phase in PHASES}
    lines = {phase: Counter() for phase in PHASES}
    for stack in stacks:
        symbols = [frame[1] for frame in stack]
        debug_names = [s["FunctionName"] for frame in stack if worker(frame) for s in debug[frame[0] - low]]
        names = symbols + debug_names
        unknown = stack[0][1] == "[unknown]"
        api_phase = next(
            (
                p
                for p in ("receive", "acknowledge")
                if any("SourceQueueSet::" + p + "(" in n or n.endswith("SourceQueueSet::" + p) for n in names)
            ),
            "other",
        )
        api[api_phase] += 1
        phases = [
            p
            for p in PHASES
            if any("ProgressStore::" + p + "(" in n or n.endswith("ProgressStore::" + p) for n in names)
        ]
        require(len(phases) <= 1, "Stack includes incompatible progress operations")
        if not phases:
            tag = "other_anchored" if any(worker(f) for f in stack) else "unanchored"
            counts[tag] += 1
            unknown_leaf[tag] += int(unknown)
            continue
        phase = phases[0]
        counts[phase] += 1
        unknown_leaf[phase] += int(unknown)
        hits = {}
        for stage, token in (
            ("encode_image", "encode_image"),
            ("install", "ProgressStore::State::install"),
            ("publish", "ProgressStore::State::publish"),
            ("checkpoint", "ProgressStore::State::checkpoint"),
            ("byte_write", "write_unsigned_le"),
            ("selector_or_applied_store", "publish_control"),
        ):
            hits[stage] = any(token in name for name in names)
            if hits[stage]:
                inclusive[phase][stage] += 1
        hits["publication_path"] = any(hits[k] for k in SITES)
        inclusive[phase]["publication_path"] += int(hits["publication_path"])
        category = next((stage for stage in SITES if hits[stage]), "outside_publication")
        exclusive[phase][category] += 1
        if hits["publish"]:
            leaf = stack[0]
            if worker(leaf):
                if hits["encode_image"] and hits["byte_write"]:
                    encoder_pcs[leaf[0] - low] += 1
                resolved = debug[leaf[0] - low]
                frame = resolved[0]
                recorded = [s for s in resolved if s["FileName"].endswith("/recorded_progress.cpp")]
                src = f"{Path(frame['FileName']).name}:{frame['Line']}"
                if recorded:
                    src += f" (recorded_progress.cpp:{recorded[-1]['Line']})"
            else:
                src = f"{leaf[1]} ({Path(leaf[2]).name})"
            lines[phase][src] += 1
    require(sum(counts.values()) == len(stacks), "Incomplete sample classification")
    return dict(
        completed=completed,
        samples=len(stacks),
        counts=dict(counts),
        unknown_leaf=unknown_leaf,
        public_api_samples=api,
        sampled_byte_write_instructions=disassembly(exe, encoder_pcs, objdump),
        estimated_user_cycles_per_message={k: n * period / completed for k, n in counts.items()},
        nested_inclusive=inclusive,
        exclusive=exclusive,
        top_publication_locations={k: v.most_common(16) for k, v in lines.items()},
    )


def derive(root, tool, objdump):
    exe = root / "angaria_loss_comparison"
    elf_id = bytes.fromhex((root / "elf.txt").read_text().split("Build ID: ")[1].split()[0])
    require(elf_id in exe.read_bytes(), "Wrong archived ELF")
    sums = profiles.read(root / "checksums.json")
    summary = profiles.read(root / "summary.json")
    used = {"angaria_loss_comparison", "elf.txt", "flags.make", "loss_comparison.cpp", "plan.json"}
    result = {}
    for path in sorted(root.glob("record-recover-*-precomputed")):
        trial = profiles.read(path / "trial.json")
        # The original replay independently validated sidecars, process affinity, counter gates,
        # sample count and the worker build ID. Bind this reanalysis to those immutable inputs.
        for name in (
            "consumer.data",
            "consumer.stacks",
            "consumer.buildids",
            "consumer.perf-command.json",
            "consumer.perf-stderr",
            "done.json",
            "trial.json",
            "consumer.bin",
            "producer.bin",
            "control.jsonl",
            "affinity.json",
        ):
            used.add(str(Path(path.name) / name))
        checked = profiles.study.validate_attempt(
            path, dict(profile=trial["profile"]), trial["case"], trial["version"]
        )
        require(
            checked["delivered"] == trial["case"]["messages"] and checked["lost"] == 0, "Missing completed events"
        )
        command = profiles.read(path / "consumer.perf-command.json")
        require(
            command[command.index("-e") + 1] == "cycles:u"
            and command[command.index("-c") + 1] == "50000"
            and command[command.index("--call-graph") + 1] == "fp",
            "Changed sample rate/events",
        )
        cell = attr_cell(path, exe, elf_id, tool, objdump, checked["delivered"])
        require(cell["samples"] == summary[path.name]["roles"]["consumer"]["samples"], "Changed sample population")
        result[path.name] = cell
    require(len(result) == 4, "Missing fixed/mixed, none/required controls")
    require(all(digest(root / f) == sums[f] for f in used), "Original raw archive inputs differ")
    return dict(
        build_id=elf_id.hex(),
        sample_period_user_cycles=50000,
        cells=result,
        source_archive="2026-12-07-benchmark-overhead-f198eaa",
        source_directory="neo-profiles/profiles-02",
        symbolizer_version=subprocess.check_output([tool, "--version"], text=True).splitlines()[:2],
        objdump_version=subprocess.check_output([objdump, "--version"], text=True).splitlines()[0],
        raw_archive_hash=digest(root / "checksums.json"),
        inputs={f: sums[f] for f in sorted(used)},
    )


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("raw", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--symbolizer", default="llvm-symbolizer")
    p.add_argument("--objdump", default="llvm-objdump")
    p.add_argument("--verify", action="store_true")
    args = p.parse_args()
    d = derive(args.raw, args.symbolizer, args.objdump)
    if args.verify:
        require(json.loads(json.dumps(d)) == profiles.read(args.output), "Derived phase attribution differs")
    else:
        profiles.save(args.output, d)
