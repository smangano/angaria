#!/usr/bin/env python3
"""Retain exact GCC release workers and selected linked x86-64 disassembly."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess

import loss_study as loss


SIDES = ("baseline", "wide", "compact")
FUNCTIONS = (
    "PublicationRecordView::destination_at", "read_destination",
    "decode_publication_record", "decode_reference", "decode_resolved_reference",
    "index_next", "choose_single", "routes_queue", "selected_destination",
    "bound_message", "RecordedSource::try_receive",
)
OBJECTS = ("producer_log.cpp.o", "producer_log_format.cpp.o", "recorded_queue.cpp.o")
NM = re.compile(r"^([a-fA-F0-9]+)\s+([a-fA-F0-9]+)\s+[TtWw]\s+(\S+)$")
INSTRUCTION = re.compile(r"^\s*[a-fA-F0-9]+:\s+([a-zA-Z][a-zA-Z0-9.]*)(?:\s+(.*))?$")
STACK = re.compile(r"^\$((?:0x)?[a-fA-F0-9]+),\s*%rsp$")
LAYOUT_SOURCE = """#include "producer_log_format.h"
#include <iostream>
int main()
{
  using namespace angaria::detail::recorded;
  std::cout << sizeof(PublicationRecordView) << ' ' << alignof(PublicationRecordView)
            << ' ' << sizeof(DestinationRecord) << '\\n';
}
"""


def run(arguments, *, text_in=None):
    return subprocess.run(arguments, input=text_in, check=True, text=True, capture_output=True).stdout


def symbols(binary):
    entries = [match.groups() for line in run(["nm", "--defined-only", "-n", "-S", str(binary)]).splitlines()
               if (match := NM.match(line))]
    names = run(["c++filt"], text_in="\n".join(row[2] for row in entries) + "\n").splitlines()
    for (offset, size, symbol), name in zip(entries, names, strict=True):
        for function in FUNCTIONS:
            if re.search(r"(?:^|::)" + re.escape(function) + r"\(", name):
                yield dict(function=function, name=name, symbol=symbol, address=offset, text_bytes=int(size, 16))
                break


def instruction_metrics(assembly):
    instructions = [result.groups() for line in assembly.splitlines() if (result := INSTRUCTION.match(line))]
    reservations = []
    calls = []
    for opcode, operand in instructions:
        if opcode.startswith("sub") and (match := STACK.match(operand or "")):
            reservations.append(int(match.group(1), 0))
        if opcode.startswith("call"):
            calls.append(operand)
    return dict(instructions=len(instructions), rsp_subtractions_bytes=reservations,
                calls_to_read_destination=sum("read_destination(" in (call or "") for call in calls))


def view_layout(source, compiler, output):
    probe = output / "view-layout.cpp"
    program = output / "view-layout"
    probe.write_text(LAYOUT_SOURCE)
    command = [compiler, "-std=gnu++20", "-O3", "-DNDEBUG", "-I", str(source / "include"),
               "-I", str(source / "src"), str(probe), "-o", str(program)]
    loss.write_json(output / "view-layout-command.json", command)
    built = subprocess.run(command, text=True, capture_output=True)
    (output / "view-layout-build.log").write_text(built.stdout + built.stderr)
    built.check_returncode()
    view_size, view_alignment, destination_size = map(int, run([str(program)]).split())
    return dict(view_bytes=view_size, view_alignment_bytes=view_alignment, destination_bytes=destination_size)


def collect(side, build, out):
    binary = build / "angaria_loss_comparison"
    cache = build / "CMakeCache.txt"
    settings = loss.provenance.cache_values(cache)
    compiler = settings["CMAKE_CXX_COMPILER"]
    source = Path(settings["CMAKE_HOME_DIRECTORY"])
    out.mkdir()
    copied = out / "worker.elf"
    shutil.copyfile(binary, copied)
    shutil.copyfile(cache, out / "CMakeCache.txt")
    object_dir = out / "objects"
    object_dir.mkdir()
    for name in OBJECTS:
        input_object = build / "CMakeFiles" / "angaria.dir" / "src" / name
        shutil.copyfile(input_object, object_dir / name)

    rows = []
    for index, row in enumerate(symbols(copied), 1):
        start = int(row["address"], 16)
        stop = start + row["text_bytes"]
        text = run(["objdump", "-d", "-C", "--no-show-raw-insn",
                    f"--start-address=0x{start:x}", f"--stop-address=0x{stop:x}", str(copied)])
        filename = f"{index:03d}-{row['function'].replace('::', '-')}.asm"
        (out / filename).write_text(text)
        rows.append(dict(row, file=filename, **instruction_metrics(text)))
    loss.require(any(row["function"] == "PublicationRecordView::destination_at" and row["instructions"]
                     for row in rows), f"Missing linked destination_at disassembly in {side}")
    result = dict(side=side, commit=run(["git", "-C", str(source), "rev-parse", "HEAD"]).strip(),
                  compiler=run([compiler, "--version"]).splitlines()[0],
                  release_flags=settings["CMAKE_CXX_FLAGS_RELEASE"],
                  worker_sha256=loss.sha256(copied), layout=view_layout(source, compiler, out), symbols=rows)
    print(f"{side}: {len(rows)} linked symbols, {result['layout']['view_bytes']} byte view", flush=True)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for side in SIDES:
        parser.add_argument(f"--{side}-build", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    options = parser.parse_args()
    output = options.output.resolve()
    output.mkdir()
    metadata = {tool: run([tool, "--version"]).splitlines()[0] for tool in ("nm", "objdump", "c++filt")}
    rows = [collect(side, getattr(options, f"{side}_build").resolve(strict=True), output / side) for side in SIDES]
    loss.require(rows[0]["layout"]["view_bytes"] == rows[-1]["layout"]["view_bytes"],
                 "Compact candidate changed the private publication view size")
    loss.write_json(output / "summary.json", dict(tools=metadata, revisions=rows))


if __name__ == "__main__":
    main()
