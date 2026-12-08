"""Reconstruct measured major faults and join their file offsets to receipt sequences."""

import argparse
from collections import Counter
import math
from pathlib import Path
import re
import struct

from fault_trace import profiles, study, require, ROLES


def mapping_table(path):
    entries = []
    for line in path.read_text().splitlines():
        fields = line.split(None, 5)
        if len(fields) == 6:
            low, high = (int(x, 16) for x in fields[0].split("-"))
            entries.append((low, high, int(fields[2], 16), int(fields[4]), fields[5]))
    return entries


def native_samples(path, build_id):
    """Read the recorded software event directly; perf script supplied symbol names only."""
    raw = path.read_bytes()
    require(raw[:8] == b"PERFILE2", "Unexpected native perf file")
    attr, attr_bytes, at, length = struct.unpack_from("<4Q", raw, 24)
    (attr_stride,) = struct.unpack_from("<Q", raw, 16)
    require(attr_stride >= 128 and attr_bytes % attr_stride == 0, "Unexpected perf attribute layout")
    event_type, _, config, period, sample_type = struct.unpack_from("<IIQQQ", raw, attr)
    # PERF_TYPE_SOFTWARE / PERF_COUNT_SW_PAGE_FAULTS_MAJ. The captured sample contains
    # IP, PID/TID, TIME, ADDR, ID and DATA_SRC in the kernel ABI's prescribed order.
    require((event_type, config, period, sample_type) == (1, 6, 1, 0x804F), "Wrong hardware/software event")
    (flags,) = struct.unpack_from("<Q", raw, attr + 40)
    (clock_id,) = struct.unpack_from("<i", raw, attr + 92)
    require(flags & (1 << 25) and clock_id == 1, "perf timestamp domain changed")
    end = at + length
    require(end <= len(raw), "Truncated native perf file")
    events = []
    while at < end:
        kind, _, size = struct.unpack_from("<IHH", raw, at)
        require(8 <= size <= end - at and kind not in (2, 13), "Truncated or lost native perf samples")
        if kind == 9:
            require(size == 56, "Unexpected native sample size")
            ip, pid, tid, timestamp, address = struct.unpack_from("<QIIQQ", raw, at + 8)
            events.append((pid, tid, timestamp, address, ip))
        at += size
    if events:
        require(build_id in raw[end:], "Missing worker build ID in native trace metadata")
    return events


def fault_events(directory, role, pid, build_id):
    samples = []
    native = native_samples(directory / (role + ".data"), build_id)
    pat = re.compile(
        r"^\s*(\d+)/(\d+)\s+(\d+)\.(\d{9}): major-faults:u:\s+([a-f\d]+) .*? \((.*?)\)\s+([a-f\d]+) (.*?) \((.*?)\)$"
    )
    pre, post = (mapping_table(directory / f"{role}.{phase}.maps") for phase in ("WARM", "DONE"))
    lines = (directory / (role + ".faults")).read_text().splitlines()
    require(len(lines) == len(native), "Decoded fault population changed")
    for raw, line in zip(native, lines):
        m = pat.fullmatch(line)
        require(m and int(m[1]) == int(m[2]) == pid, "Missing or foreign task fault")
        address = int(m[5], 16)
        timestamp = int(m[3]) * 10**9 + int(m[4])
        require(raw == (pid, pid, timestamp, address, int(m[7], 16)), "Decoded event differs from raw perf sample")
        found = [entry for entry in pre if entry[0] <= address < entry[1]]
        require(len(found) == 1 and found[0] in post and found[0][4] == m[6], "Fault mapping identity changed")
        low, _, offset, inode, name = found[0]
        ip = int(m[7], 16)
        code = [entry for entry in pre if entry[0] <= ip < entry[1]]
        require(len(code) == 1 and code[0] in post and code[0][4] == m[9], "Faulting instruction mapping changed")
        samples.append(
            (
                int(m[3]) * 10**9 + int(m[4]),
                offset + address - low,
                inode,
                Path(name).name,
                m[8] + " (" + Path(m[9]).name + ")",
            )
        )
    require(all(a[0] <= b[0] for a, b in zip(samples, samples[1:])), "Unsorted fault samples")
    return samples


def proc_faults(directory, role, pid):
    counts = []
    for phase in ("WARM", "DONE"):
        line = (directory / f"{role}.{phase}.stat").read_text()
        require(int(line.split()[0]) == pid, "Unrelated task snapshot")
        counts.append(int(line.rsplit(") ", 1)[1].split()[9]))
    return counts[1] - counts[0]


def quantile(values, q):
    return sorted(values)[math.ceil(len(values) * q) - 1]


def split_metric(values):
    cutoff = quantile([n for _, n in values], 0.99)
    result = {"p99_cutoff_ns": cutoff}
    for phase, tag in ((True, "page_first"), (False, "other")):
        group = [n for boundary, n in values if boundary == phase]
        result[tag] = dict(
            n=len(group),
            p50_ns=quantile(group, 0.5),
            p95_ns=quantile(group, 0.95),
            p99_ns=quantile(group, 0.99),
            at_or_above_p99=sum(n >= cutoff for n in group),
        )
    return result


def verify_cell(directory, meta, build_id):
    info = profiles.read(directory / "case.json")
    case, policy, trace = info["case"], info["policy"], info["trace"]
    require(
        case
        == dict(
            inputs=1,
            messages=65536,
            warmup=512,
            consumer_delay_ms=0,
            ring_slots=64,
            payload_bytes=case["payload_bytes"],
            payload_work="precomputed",
            budget_ms=90000,
            **({"payload_schedule": "mixed"} if case["payload_bytes"] == 1024 else {}),
        ),
        "Unexpected worker conditions",
    )
    require(
        case["payload_bytes"] in (64, 1024) and policy in ("recover-none", "recover-required"),
        "Unexpected trace policy",
    )
    shape = "fixed" if case["payload_bytes"] == 64 else "mixed"
    require(directory.name == shape + "-" + policy + ("-trace" if trace else "-control"), "Wrong trial label")
    checked = study.validate_attempt(directory, dict(profile=policy), case, meta["version"])
    require(checked["delivered"] == 65536 and checked["lost"] == 0, "Incomplete trial")
    done = profiles.read(directory / "done.json")
    require(profiles.read(directory / "affinity.json")["requested"] == [2, 3], "Changed affinity")
    actors = {}
    receipt_events = []
    (header,) = directory.glob("*.progress.ang.header")
    data = header.read_bytes()
    (inode,) = struct.unpack_from("<Q", data, 64)
    (base,) = struct.unpack_from("<Q", data, 120)
    (limit,) = struct.unpack_from("<Q", data, 168)
    require(base % meta["page_size"] == 0 and (limit - base) % 64 == 0, "Unexpected receipt alignment")
    control = [study.load_json(l) for l in (directory / "control.jsonl").read_text().splitlines()]
    setup = profiles.read(directory / "setup.command.json")
    binary = Path(setup[0])
    session = Path(setup[setup.index("--directory") + 1])
    require(binary.parent.name == (meta.get("pair_arm") or "profiled"), "Actor executable is from the wrong arm")
    require(profiles.same_command(setup, study.command(binary, "setup", policy, case, session)), "Wrong setup argv")
    for role in ROLES:
        command = profiles.read(directory / (role + ".command.json"))
        require(
            command == next(row["argv"] for row in control if row["kind"] == "start" and row["worker"] == role)
            and profiles.same_command(command[3:], study.command(binary, role, policy, case, session, command[-1]))
            and Path(command[-1]).name == role + ".bin",
            "Wrong worker argv",
        )
        pid = done[role]["pid"]
        count = proc_faults(directory, role, pid)
        actor = dict(major_faults=count)
        if trace:
            rows = [r for r in control if r["worker"] == role]
            labels = [
                r["value"].split()[0]
                if r["kind"] == "command"
                else r["value"]["event"]
                if r["kind"] == "event"
                else r["kind"]
                for r in rows
            ]
            require(
                labels.index("WARM")
                < labels.index("perf-enabled")
                < labels.index("START")
                < labels.index("DONE")
                < labels.index("perf-stopped")
                < labels.index("FINISH"),
                "Invalid trace barriers",
            )
            samples = fault_events(directory, role, pid, build_id)
            require(
                len(samples) == count
                and all(done[role]["active_start_ns"] <= s[0] <= done[role]["end_ns"] for s in samples),
                "Dropped or out-of-window fault",
            )
            actor["mappings"] = dict(Counter(s[3] for s in samples))
            actor["instructions"] = dict(Counter(s[4] for s in samples))
            if role == "consumer":
                for timestamp, offset, observed_inode, name, _ in samples:
                    require(
                        base <= offset < limit
                        and offset % meta["page_size"] == 0
                        and observed_inode == inode
                        and name + ".header" == header.name,
                        "Consumer fault outside the receipt ledger",
                    )
                    receipt_events.append(((offset - base) // 64 + 1, timestamp))
            else:
                require(all(s[3].endswith(".messages.ang") for s in samples), "Producer fault outside a message log")
        actors[role] = actor
    measured = study.raw_rows(directory / "consumer.bin")[case["warmup"] :]
    producer = study.raw_rows(directory / "producer.bin")[case["warmup"] :]
    interval = meta["page_size"] // 64
    wanted = [r[2] for r in measured if (r[2] - 1) % interval == 0]
    if trace:
        expected = wanted if policy == "recover-required" else []
        if meta.get("pair_arm") == "candidate":
            # Preparation may leave zero, some or all prefix faults. Read that outcome from the trace.
            observed_sequences = {seq for seq, _ in receipt_events}
            expected = [seq for seq in expected if seq in observed_sequences]
        require([s for s, _ in receipt_events] == expected, "Receipt page cadence changed")
    times = dict(receipt_events)
    delivery, ack, service, queued_service, before_return = [], [], [], [], []
    previous = None
    for row, publication in zip(measured, producer):
        seq, start, observed, acknowledged = row[2], row[4], row[5], row[6]
        boundary = (seq - 1) % interval == 0
        delivery.append((boundary, observed - start))
        if acknowledged:
            ack.append((boundary, acknowledged - observed))
        if previous is not None:
            service.append((boundary, observed - previous))
            if publication[5] <= previous:
                queued_service.append((boundary, observed - previous))
        if seq in times:
            require(
                (previous or done["consumer"]["active_start_ns"]) <= times[seq] <= observed,
                "Receipt fault not inside its receive interval",
            )
            before_return.append(observed - times[seq])
        previous = acknowledged or observed
    result = dict(
        actors=actors,
        completed=len(measured),
        receipt_base=base,
        receipt_end=limit,
        page_bytes=meta["page_size"],
        receipt_bytes=64,
        seq_period=interval,
        receipt_faults_before_receive=len(before_return) if trace else None,
        send_start_to_receive=split_metric(delivery),
        previous_completion_to_receive=split_metric(service),
        already_accepted_to_next_receive=split_metric(queued_service),
    )
    result["receipt_fault_first_sequence"] = receipt_events[0][0] if receipt_events else None
    result["first_fault_after_first_mib"] = next(
        (seq for seq, _ in receipt_events if (seq - 1) * 64 >= 1024 * 1024), None
    )
    result["receipt_fault_last_sequence"] = receipt_events[-1][0] if receipt_events else None
    result["within_first_mib_receipt_faults"] = sum((seq - 1) * 64 < 1024 * 1024 for seq, _ in receipt_events)
    result["after_first_mib_receipt_faults"] = len(receipt_events) - result["within_first_mib_receipt_faults"]
    if not trace:
        result["within_first_mib_receipt_faults"] = None
        result["after_first_mib_receipt_faults"] = None
    prefix_samples = 1024 * 1024 // 64 - case["warmup"]
    result["phases"] = {}
    for name, sl in (("prepared_range", slice(None, prefix_samples)), ("later_range", slice(prefix_samples, None))):
        # The first measured receive lacks a previous measured completion.
        service_cut = prefix_samples - 1
        svc = service[:service_cut] if name == "prepared_range" else service[service_cut:]
        result["phases"][name] = dict(delivery=split_metric(delivery[sl]), service=split_metric(svc))
        if ack:
            result["phases"][name]["ack"] = split_metric(ack[sl])
    if ack:
        result["receive_to_ack"] = split_metric(ack)
    if before_return:
        result["fault_to_receive_ns"] = dict(p50=quantile(before_return, 0.5), p99=quantile(before_return, 0.99))
    return result


def reconstruct(root):
    meta = profiles.read(root / "metadata.json")
    require(meta["clock"] == "CLOCK_MONOTONIC" and meta["page_size"] == 4096, "Unexpected clock or host")
    build_id = bytes.fromhex((root / "elf.txt").read_text().split("Build ID: ")[1].split()[0])
    require(build_id in (root / "angaria_loss_comparison").read_bytes(), "Archived executable build ID changed")
    cells = {p.parent.name: verify_cell(p.parent, meta, build_id) for p in sorted(root.glob("*/case.json"))}
    require(len(cells) == 8, "Missing trace or control")
    return cells


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("root", type=Path)
    p.add_argument("output", type=Path)
    p.add_argument("--verify", action="store_true")
    p.add_argument("--all", action="store_true", help="Replay debug baseline and both optimized arms")
    args = p.parse_args()
    if args.all:
        result = {
            name: reconstruct(args.root / name)
            for name in ("fault-trace-01", "fault-baseline-01", "fault-candidate-01")
        }
    else:
        result = reconstruct(args.root)
    if args.verify:
        require(result == profiles.read(args.output), "Reconstructed attribution changed")
    else:
        profiles.save(args.output, result)
