"""Count x86-64 publication and outlined encoder instructions in the frozen executables."""

import argparse
from collections import Counter
import hashlib
import json
from pathlib import Path
import re
import subprocess


def run(*command):
    return subprocess.check_output(command, text=True)


def measure(binary, nm, objdump):
    table = run(nm, "--defined-only", "--print-size", "--demangle", binary)
    result = {}
    functions = re.compile(
        r"::(?:ProgressStore::State::publish|encode_(?:image|source|input|group|receipt|gap)|write_image_word)(?:\(|<)"
    )
    state = "angaria::detail::recorded::ProgressStore::State::publish("
    for line in table.splitlines():
        m = re.fullmatch(r"([0-9a-f]+)\s+([0-9a-f]+)\s+[tTwW]\s+(.+)", line)
        if not m:
            continue
        addr, size, name = m.groups()
        shared_helper = "angaria::detail::write_native_unsigned_le<" in name
        if not shared_helper and (
            "angaria::detail::recorded::" not in name or not functions.search(name)
        ):
            continue
        start, length = int(addr, 16), int(size, 16)
        dump = run(
            objdump,
            "--demangle",
            "-d",
            "--x86-asm-syntax=intel",
            f"--start-address={start}",
            f"--stop-address={start + length}",
            binary,
        )
        counts, calls = Counter(), Counter()
        pos = start
        for address, raw, op, args in re.findall(
            r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )*[0-9a-f]{2})\s+([A-Za-z0-9.]+)([^\n]*)$",
            dump,
            re.M,
        ):
            if int(address, 16) != pos:
                raise ValueError(f"{name}: missing byte coverage at {pos:#x}")
            pos += len(bytes.fromhex(raw))
            counts[op] += 1
            if op == "call":
                calls[args.split("<", 1)[-1].strip().removesuffix(">")] += 1
        if pos != start + length:
            raise ValueError(f"{name}: decoded {pos - start} of {length} bytes")
        result[name] = dict(
            size_bytes=length,
            instructions=counts.total(),
            mnemonics=dict(sorted(counts.items())),
            direct_and_indirect_call_sites=dict(sorted(calls.items())),
        )
    if not any(n.startswith(state) for n in result):
        raise ValueError("Missing publication symbol in x86 ELF")
    return dict(sha256=hashlib.sha256(binary.read_bytes()).hexdigest(), symbols=result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("builds", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--nm", default="llvm-nm")
    parser.add_argument("--objdump", default="llvm-objdump")
    args = parser.parse_args()
    result = dict(
        scope="Static symbol bodies, including alternate paths and exception handling",
        nm=run(args.nm, "--version").splitlines()[:2],
        objdump=run(args.objdump, "--version").splitlines()[:2],
    )
    for arm in ("baseline", "candidate"):
        result[arm] = measure(
            args.builds / arm / "angaria_loss_comparison", args.nm, args.objdump
        )
    args.output.write_text(json.dumps(result, sort_keys=True, indent=2) + "\n")
