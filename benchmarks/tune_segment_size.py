#!/usr/bin/env python3
"""Compare recorded producer segment sizes on the filesystem where they will run."""

import argparse
from pathlib import Path
import platform
from statistics import median
import sys
import tempfile
import traceback

from producer_log_segment_study import HEADER_BYTES, inspect_storage
from run_ipc_comparison import pinned_dependency
import source_selection_study as source

MIB = 1024 * 1024
WARMUP = 2048
VERSION = Path(__file__).resolve().parents[1] / "VERSION"


def planned_attempts(args, parser):
    segment_sizes = sorted(set(args.segments_kib))
    if len(segment_sizes) < 2 or min(segment_sizes) <= 0:
        parser.error("--segments-kib needs at least two distinct positive sizes")
    if not 64 <= args.payload_bytes <= 4096 or args.payload_bytes % 8:
        parser.error("--payload-bytes must be a multiple of 8 from 64 to 4096")
    if not 1 <= args.credits <= 65_536 or args.rounds < 1 or not 0 <= args.offer_rate <= 10**9:
        parser.error("Use 1–65536 credits, at least one round, and 0–1000000000 offers/s")
    if args.cpus and (sys.platform != "linux" or min(args.cpus) < 0 or args.cpus[0] == args.cpus[1]):
        parser.error("--cpus needs two distinct nonnegative CPU numbers on Linux")
    record_bytes = (160 + args.payload_bytes + 63) // 64 * 64
    capacities = {size: (size * 1024 - HEADER_BYTES) // record_bytes for size in segment_sizes}
    if min(capacities.values()) < 1:
        parser.error("Every segment must fit its 4 KiB header plus a complete encoded record")
    largest_capacity = capacities[segment_sizes[-1]]
    messages = max(16_384, 12 * largest_capacity) if args.messages is None else args.messages
    if not 1 <= messages <= 262_144:
        parser.error("Set --messages to 1–262144 or choose smaller comparison segments")
    missing = [str(size) for size, capacity in capacities.items()
               if (WARMUP + messages - 1) // capacity == (WARMUP - 1) // capacity]
    if missing:
        parser.error("Increase --messages until the measured stream crosses a boundary for every size. "
                     "Missing rotation at " + ", ".join(missing) + " KiB")
    if args.credits > WARMUP + messages:
        parser.error("--credits must fit within the producer's publication count")
    for size, capacity in capacities.items():
        files = (messages + WARMUP + capacity - 1) // capacity
        if HEADER_BYTES + files * size * 1024 > 512 * MIB or files > 65_536:
            parser.error("A trial exceeds the benchmark's 512 MiB or 65536 segment limit")
    budget_ms = max(30_000, (1000 * messages // args.offer_rate + 10_000) if args.offer_rate else 0)
    if budget_ms > 600_000:
        parser.error("Increase --offer-rate or decrease --messages for a trial below ten minutes")
    case = dict(
        inputs=1,
        layout="distinct",
        payload_bytes=args.payload_bytes,
        messages=messages,
        warmup=WARMUP,
        budget_ms=budget_ms,
        ring_slots=args.credits,
        storage_snapshot=1,
    )
    if args.offer_rate:
        case["offer_rate"] = args.offer_rate

    attempts = []
    for index in range(args.rounds):
        offset = index % len(segment_sizes)
        order = segment_sizes[offset:] + segment_sizes[:offset]
        if (index // len(segment_sizes)) % 2:
            order.reverse()
        for size in order:
            attempts.append(
                dict(
                    # Match the key order in the saved JSON when replay builds its command.
                    case=dict(sorted(dict(case, segment_bytes=size * 1024).items())),
                    request=dict(
                        attempt=len(attempts) + 1,
                        round=index + 1,
                        profile=f"strict-{args.acknowledgment}",
                        mode="segmented",
                        payload=args.payload_bytes,
                    ),
                )
            )
    return attempts


def collect(args, parser):
    attempts = planned_attempts(args, parser)
    binary = args.binary.resolve(strict=True)
    root = args.session_root.resolve(strict=True)
    if not binary.is_file() or not root.is_dir():
        parser.error("Provide a worker executable and an existing session-root directory")
    if args.output is None:
        output = Path(tempfile.mkdtemp(prefix="angaria-segment-tuning-", dir=Path.cwd()))
    else:
        output = args.output.resolve()
        output.mkdir(parents=True)
    cpus = dict(zip(("producer-0", "consumer"), args.cpus)) if args.cpus else None
    manifest = dict(
        version=VERSION.read_text().strip(),
        host=platform.platform(),
        binary=str(binary),
        worker_sha256=source.sha256(binary),
        session_root=str(root),
        cpus=cpus,
        attempts=attempts,
    )
    source.write_json(output / "manifest.json", manifest)
    print(f"Evidence directory {output}", flush=True)
    for attempt in attempts:
        request, case = attempt["request"], attempt["case"]
        path = output / f"attempt-{request['attempt']:03d}"
        path.mkdir()
        source.write_json(path / "request.json", attempt)
        try:
            source.execute(
                str(binary), request, case, path, case["budget_ms"] / 1000 + 30, 50, cpus, session_root=root
            )
        except BaseException:
            (path / "failure.txt").write_text(traceback.format_exc(), encoding="utf-8")
            raise
        print(
            f"Collected {request['attempt']}/{len(attempts)} at {case['segment_bytes'] // 1024} KiB",
            flush=True,
        )
    source.require(
        source.sha256(binary) == manifest["worker_sha256"], "Benchmark executable changed during collection"
    )
    print("Verifying original worker logs, extent headers and every payload digest", flush=True)
    rows = reconstruct(output)
    source.write_json(output / "results.json", rows)
    display(rows)


def reconstruct(output):
    manifest = source.load_json((output / "manifest.json").read_text())
    rows = []
    for attempt in manifest["attempts"]:
        request, case = attempt["request"], attempt["case"]
        path = output / f"attempt-{request['attempt']:03d}"
        source.require(
            source.load_json((path / "request.json").read_text()) == attempt,
            "Attempt differs from manifest",
        )
        trial = source.validate_attempt(
            path,
            request,
            case,
            manifest["version"],
            pinned_dependency(),
            manifest["cpus"],
            manifest["binary"],
        )
        actors = source.load_json((path / "actors.json").read_text())
        sent = source.read_samples(path / "producer-0.samples.bin")
        storage, _ = inspect_storage(path, request, case, actors, sent)
        row = dict(
            request,
            segment_bytes=case["segment_bytes"],
            completed_messages=trial["delivered"],
            completed_per_second=trial["completed_per_second"],
            delivery_p99_ns=trial["per_input"][0]["delivery"]["p99_ns"],
            rotations=storage["segment_rotations"],
            worst_rotation_ns=storage["first_send_in_segment_max_ns"],
            allocated_bytes=storage["producer_log_allocated_bytes"],
        )
        observed = source.read_samples(path / "consumer.samples.bin")[case["warmup"] :]
        rate = case.get("offer_rate", 0)
        if rate:
            intervals = []
            for sample in observed:
                scheduled = actors["t0_ns"] + (sample[1] - case["warmup"]) * 10**9 // rate
                source.require(scheduled <= sample[2], "Producer offered a message ahead of schedule")
                intervals.append(sample[3] - scheduled)
            ordered = sorted(intervals)
            for permille, key in ((990, "scheduled_p99_ns"), (999, "scheduled_p999_ns")):
                row[key] = ordered[(permille * len(ordered) + 999) // 1000 - 1]
        if request["profile"] == "strict-required":
            row["acknowledgment_p99_ns"] = trial["per_input"][0]["acknowledgment"]["p99_ns"]
        rows.append(row)
    source.require(rows, "No trials in manifest")
    return rows


def display(rows):
    columns = [
        ("Completed kmsg/s", "completed_per_second", 1000),
        ("Actual p99 µs", "delivery_p99_ns", 1000),
        ("Scheduled p99 µs", "scheduled_p99_ns", 1000),
        ("Scheduled p99.9 µs", "scheduled_p999_ns", 1000),
        ("Actual ACK p99 µs", "acknowledgment_p99_ns", 1000),
        ("Worst rotation µs", "worst_rotation_ns", 1000),
        ("Allocated MiB", "allocated_bytes", MIB),
        ("Rotations", "rotations", 1),
    ]
    columns = [col for col in columns if col[1] in rows[0]]
    print("\nMedians across trials (worst rotation is each trial's longest boundary send)")
    print(" | ".join(["Segment KiB", "TOML bytes", *(title for title, _, _ in columns)]))
    for size in sorted({row["segment_bytes"] for row in rows}):
        group = [row for row in rows if row["segment_bytes"] == size]
        print(
            " | ".join(
                [
                    str(size // 1024),
                    str(size),
                    *(f"{median(row[key] for row in group) / scale:.2f}" for _, key, scale in columns),
                ]
            )
        )
    if min(row["rotations"] for row in rows) < 12:
        print(
            "Some trials crossed fewer than 12 rotations. Increase --messages before relying on rotation tails."
        )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run", help="collect, verify and summarize a segment-size sweep")
    run.add_argument("binary", type=Path, help="Release angaria_source_selection_comparison executable")
    run.add_argument(
        "--session-root",
        type=Path,
        default=Path("/tmp"),
        help="existing directory on the target filesystem",
    )
    run.add_argument(
        "--output", type=Path, help="new evidence directory (defaults to a unique directory here)"
    )
    run.add_argument("--segments-kib", type=int, nargs="+", default=[256, 1024, 4096])
    run.add_argument("--acknowledgment", choices=("none", "required"), default="none")
    run.add_argument("--payload-bytes", type=int, default=1024)
    run.add_argument("--credits", type=int, default=64)
    run.add_argument(
        "--offer-rate", type=int, default=100_000, help="messages/s, or 0 to measure saturation"
    )
    run.add_argument("--rounds", type=int, default=3)
    run.add_argument(
        "--messages", type=int, help="measured messages per trial (default covers at least 12 rotations)"
    )
    run.add_argument(
        "--cpus", type=int, nargs=2, metavar=("PRODUCER", "CONSUMER"), help="optional Linux CPU affinity"
    )
    verify = commands.add_parser("verify", help="reconstruct an existing sweep from its original evidence")
    verify.add_argument("output", type=Path)
    args = parser.parse_args()
    if args.command == "run":
        collect(args, run)
    else:
        rows = reconstruct(args.output)
        source.require(
            rows == source.load_json((args.output / "results.json").read_text()), "Saved results differ"
        )
        display(rows)


if __name__ == "__main__":
    main()
