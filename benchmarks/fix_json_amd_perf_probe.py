#!/usr/bin/env python3
"""Qualify actual userspace PMU counters before a separate AMD profile run."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys


GENERIC_EVENTS = ("cycles:u", "instructions:u")
REFILL_EVENTS = (
    ("ls_dmnd_fills_from_sys.all", "ls_dc_refills_from_sys.all",
     "ls_dc_refills_from_system.all", "ls_data_cache_refills_from_system.all"),
    ("ls_hw_pf_dc_fills.all", "ls_hw_pf_dc_fills.local_l2"),
)
LOCAL_REFILLS = ("ls_dmnd_fills_from_sys.local_l2", "ls_dc_refills_from_sys.local_l2")
GENOA_DOCUMENTATION = "https://docs.amd.com/r/en-US/57368-uProf-user-guide/7.9.1.2.-Predefined-Core-PMC-Events"
PROBE_WORKLOAD = "data=bytearray(8<<20); sum(data[::64]); sum(range(2_000_000))"


def capture(argv, destination):
    with destination.open("xb") as output:
        output.write((json.dumps(argv) + "\n").encode())
        output.flush()
        try:
            return subprocess.run(argv, stdout=output, stderr=subprocess.STDOUT, check=False,
                                  timeout=20, env={**os.environ, "LC_ALL": "C"}).returncode
        except (OSError, subprocess.TimeoutExpired) as error:
            output.write((str(error) + "\n").encode())
            return -1


def find_perf(output):
    standard = shutil.which("perf")
    candidates = ([Path(standard)] if standard else []) + sorted(Path("/usr/lib/linux-tools").glob("*/perf"),
                                                                  reverse=True)
    for index, path in enumerate(candidates):
        if capture([str(path), "--version"], output / f"perf-version-{index}.log") == 0:
            return str(path.resolve())
    return None


def probe(executable, name, output, use_sudo):
    tag = name.replace(":", "-") + ("-sudo" if use_sudo else "")
    counts = output / (tag + ".csv")
    command = (["sudo", "-n"] if use_sudo else []) + [executable, "stat", "--no-big-num", "-x", ";",
                                                     "-o", str(counts), "-e", name, "--",
                                                     sys.executable, "-B", "-c", PROBE_WORKLOAD]
    if capture(command, output / (tag + ".log")) != 0 or not counts.is_file():
        return False
    spellings = (name.lower(), name.lower().removesuffix(":u"))
    for line in counts.read_text().splitlines():
        fields = line.split(";")
        if len(fields) >= 3 and fields[2].strip().lower() in spellings:
            try:
                return float(fields[0]) > 0
            except ValueError:
                return False
    return False


def qualify(executable, name, output, perf_list):
    use_sudo = False
    available = probe(executable, name, output, use_sudo)
    if not available:
        use_sudo = True
        available = probe(executable, name, output, use_sudo)
    if available:
        return {"name": name, "sudo": use_sudo, "pmu_alias": perf_list}
    return None


def qualifies_genoa(output):
    path = output / "lscpu.log"
    if capture(["lscpu"], path) != 0:
        return False
    fields = dict(tuple(field.strip() for field in line.split(":", 1))
                  for line in path.read_text().splitlines() if ":" in line)
    return (fields.get("Architecture"), fields.get("Vendor ID"), fields.get("CPU family"), fields.get("Model")) == (
        "x86_64", "AuthenticAMD", "25", "17")


def qualify_first(executable, names, aliases, output):
    for alias in names:
        if alias in aliases:
            counter = qualify(executable, alias + ":u", output, alias)
            if counter:
                return counter
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", required=True, type=Path)
    options = parser.parse_args()
    output = options.output.resolve()
    output.mkdir(parents=True)
    genoa = qualifies_genoa(output)
    executable = find_perf(output)
    result = {"available": False, "executable": executable, "events": []}
    if executable:
        raw = output / "perf-list-raw.log"
        details = output / "perf-list-details.log"
        capture([executable, "list", "--raw-dump"], raw)
        capture([executable, "list", "--details", "--long-desc"], details)
        alias_pattern = r"[a-z][a-z0-9_]*(?:\.[a-z0-9_]+)+"
        aliases = set(re.findall(alias_pattern, raw.read_text(errors="replace") + details.read_text(errors="replace")))
        for event in GENERIC_EVENTS:
            counter = qualify(executable, event, output, None)
            if counter:
                result["events"].append(counter)
        aggregate, prefetch = REFILL_EVENTS
        refills = qualify_first(executable, aggregate, aliases, output)
        if not refills and genoa:
            # AMD uProf 4th Gen table. PMCx044, unit mask 0xdf, all L1 data refills.
            refills = qualify(executable, "rDF44:u", output, None)
            if refills:
                refills.update(amd_event="L1_DC_REFILLS_ALL", event_select="0x44", unit_mask="0xdf",
                               cpu_family=25, cpu_model=17, source=GENOA_DOCUMENTATION)
        if not refills:
            refills = qualify_first(executable, LOCAL_REFILLS, aliases, output)
        if refills:
            result["events"].append(refills)
        prefetched = qualify_first(executable, prefetch, aliases, output)
        if prefetched:
            result["events"].append(prefetched)
    result["available"] = bool(result["events"])
    (output / "capabilities.json").write_text(json.dumps(result, indent=2, sort_keys=True) + "\n")
    print(json.dumps(result, indent=2, sort_keys=True))
    if not result["available"]:
        print("No usable PMU counters on this runner. The uninstrumented timings can still run.")


if __name__ == "__main__":
    main()
