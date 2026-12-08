"""Measure static AArch64 instruction counts in the frozen Neo release ELFs."""
import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess


def run(*argv):
    return subprocess.check_output(argv, text=True)


def analyze(binary, nm, objdump):
    table = run(nm, "--defined-only", "--print-size", "--demangle", binary)
    bodies = {}
    for line in table.splitlines():
        match = re.fullmatch(r"([0-9a-f]+)\s+([0-9a-f]+)\s+[tTwW]\s+(.+)", line)
        if not match:
            continue
        address, size, name = match.groups()
        if "angaria::detail::recorded::" not in name:
            continue
        if not re.search(r"::(?:ProgressStore::State::publish|encode_(?:image|source|input|group|receipt|gap)|write_image_word)(?:\(|<)", name):
            continue
        start, size = int(address, 16), int(size, 16)
        disasm = run(objdump, "-d", "--demangle", "--no-show-raw-insn", f"--start-address={start}",
                     f"--stop-address={start + size}", binary)
        rows = re.findall(r"^[ \t]*([a-f0-9]+):[ \t]+(\S+)[ \t]*(.*?)$", disasm, re.MULTILINE)
        if [int(addr, 16) for addr, _, _ in rows] != list(range(start, start + size, 4)):
            raise ValueError(f"{name}: incomplete AArch64 symbol disassembly")
        inserts, shifts, calls = [], [], Counter()
        for addr, op, operands in rows:
            if op in ("ins", "mov") and re.match(r"v\d+\.b\[\d+\],", operands):
                inserts.append(f"0x{addr} {op} {operands}")
            if op == "ushr":
                shifts.append(f"0x{addr} {op} {operands}")
            if op == "bl":
                calls[operands.partition(" <")[2].removesuffix(">") or operands] += 1
        bodies[name] = dict(start=hex(start), size_bytes=size, static_instructions=len(rows),
                            byte_lane_inserts=len(inserts), ushr=len(shifts),
                            example_inserts=inserts[:4], example_ushr=shifts[:4], direct_call_sites=dict(calls))
    if not any("ProgressStore::State::publish(" in name for name in bodies):
        raise ValueError(f"Missing progress publication symbol in {binary}")
    return dict(binary_sha256=hashlib.sha256(binary.read_bytes()).hexdigest(), symbols=bodies)


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("builds", type=Path, help="Directory containing baseline and candidate build evidence")
    cli.add_argument("output", type=Path)
    cli.add_argument("--nm", default="llvm-nm")
    cli.add_argument("--objdump", default="llvm-objdump")
    args = cli.parse_args()
    result = dict(scope="Full sized ELF symbol bodies, including alternate paths and exception handling. Counts are static. Byte-lane inserts include mov/ins aliases with a vN.b[index] destination; ushr counts all unsigned shift-right instructions. Direct calls are listed to identify outlined work.")
    result["tools"] = {name: run(tool, "--version").splitlines()[:2]
                       for name, tool in (("nm", args.nm), ("objdump", args.objdump))}
    for arm in ("baseline", "candidate"):
        result[arm] = analyze(args.builds / arm / "angaria_loss_comparison", args.nm, args.objdump)
    args.output.write_text(json.dumps(result, indent=2) + "\n")
