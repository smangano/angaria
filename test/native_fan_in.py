#!/usr/bin/env python3
"""Run lesson 17's independent producers and public multi-input consumer.

This is an application correctness walkthrough, not a timing benchmark. Pipes
carry readiness/control only. Every Tick travels through a public QueueWriter
and SourceQueueSet, and replay reads the accepted producer logs.
"""
import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True
from native_pipeline import Walkthrough, check, records, validate_lines


POLICIES = ("round_robin", "strict", "fair", "weighted_random")
SENT = (r"SENT input=(?P<input>\d+) number=(?P<number>\d+) price=(?P<price>\d+) "
        r"task=(?P<task>\d+) incarnation=(?P<incarnation>\d+) publication=(?P<publication>\d+)")
RECEIVED = (r"RECEIVED input=(?P<input>\d+) number=(?P<number>\d+) price=(?P<price>\d+) "
            r"task=(?P<task>\d+) incarnation=(?P<incarnation>\d+) publication=(?P<publication>\d+) "
            r"queue_sequence=(?P<queue_sequence>\d+) issuance=(?P<issuance>\d+) copied=yes")
REPLAY = SENT.replace("SENT", "REPLAY", 1) + r" queue_sequence=(?P<queue_sequence>\d+)"
GAP = r"GAP input=(?P<input>\d+) first=(?P<first>\d+) last=(?P<last>\d+)"
ACK = r"ACK input=(?P<input>\d+) number=(?P<number>\d+)"
NO_ACK = ACK.replace("ACK", "NO_ACK", 1)
CONSUMER_READY = r"READY fan-in-consumer incarnation=(?P<incarnation>\d+)"


def integers(output, prefix, pattern):
    return [{key: int(value) for key, value in row.items()} for row in records(output, prefix, pattern)]


def write_configuration(fixture, workspace, policy, acknowledgment, delivery, ring=None):
    text = fixture.read_text()
    for before, after in (("selection = \"round_robin\"", f'selection = "{policy}"'),
                          ("acknowledgment = \"required\"", f'acknowledgment = "{acknowledgment}"'),
                          ("delivery = \"recover_from_log\"", f'delivery = "{delivery}"'),
                          ("ring_capacity = 4", f'ring_capacity = {ring or (2 if delivery == "allow_loss" else 4)}')):
        check(text.count(before) == 1, "Application fixture unexpectedly changed")
        text = text.replace(before, after, 1)
    if policy == "weighted_random":
        text = text.replace('owner = "Consumer"', 'owner = "Consumer"\nrandom_seed = 0', 1)
    configuration = workspace / "settings.toml"
    configuration.write_text(text)
    return configuration


def expected_order(policy, per_input):
    # Immutable examples with priorities 1/2/3 and every input ready before
    # receiving starts. Random's seed0 is meaningful only for this readiness.
    examples = {
        3: dict(round_robin=[0, 1, 2] * 3, strict=[2] * 3 + [1] * 3 + [0] * 3,
                fair=[2, 2, 2, 1, 1, 0, 1, 0, 0], weighted_random=[1, 0, 1, 2, 1, 2, 2, 0, 0]),
        2: dict(round_robin=[0, 1, 2] * 2, strict=[2, 2, 1, 1, 0, 0],
                fair=[2, 2, 1, 1, 0, 0], weighted_random=[1, 0, 1, 0, 2, 2]),
    }
    return examples[per_input][policy]


def sent_records(output):
    validate_lines(output, [SENT, r"READY fan-in-feed input=\d+"], "Feed")
    return integers(output, "SENT ", SENT)


def validate_consumption(output, accepted, acknowledgment, expected, first, count, incarnation):
    validate_lines(output, [CONSUMER_READY, RECEIVED, GAP, ACK, NO_ACK, r"CONSUMED messages=\d+ gaps=\d+"], "Consumer")
    ready = integers(output, "READY fan-in-consumer ", CONSUMER_READY)
    check(ready == [dict(incarnation=incarnation)], "Consumer claim/replacement identity differs")
    messages = integers(output, "RECEIVED ", RECEIVED)
    check(len(messages) == count and [row["input"] for row in messages] == expected,
          f"Policy order differs: {[row['input'] for row in messages]!r} != {expected!r}")
    next_sequence = [first] * 3
    for row in messages:
        input_id, number = row["input"], row["number"]
        check(number == next_sequence[input_id] and row["queue_sequence"] == number,
              "An input skipped, duplicated or reordered a Tick")
        next_sequence[input_id] += 1
        original = accepted[input_id, number]
        check({key: row[key] for key in original} == original, "Message header/payload changed across producer replacement")
        check((row["issuance"] > 0) == (acknowledgment == "required"), "Delivery token mode differs")
    certificates = integers(output, "ACK ", ACK)
    uncertified = integers(output, "NO_ACK ", NO_ACK)
    expected_pairs = [dict(input=row["input"], number=row["number"]) for row in messages]
    check((certificates, uncertified) == ((expected_pairs, []) if acknowledgment == "required" else ([], expected_pairs)),
          "Processing certification and unacknowledged delivery were conflated")
    gap_rows = integers(output, "GAP ", GAP)
    check(output.splitlines()[-1] == f"CONSUMED messages={count} gaps={len(gap_rows)}", "Completion totals differ")
    return messages, gap_rows


def check_archive_and_progress(run, configuration, accepted, acknowledgment, loss):
    replay = run.command("replay", "fan-in-replay", configuration).stdout
    validate_lines(replay, [REPLAY, r"RECORDED messages=\d+"], "Replay")
    rows = integers(replay, "REPLAY ", REPLAY)
    check(len(rows) == len(accepted) and replay.splitlines()[-1] == f"RECORDED messages={len(accepted)}",
          "Replay omitted or added an accepted publication")
    seen = set()
    for row in rows:
        key = row["input"], row["number"]
        check(key not in seen and key in accepted and row["queue_sequence"] == key[1], "Invalid replay coverage")
        seen.add(key)
        check({field: row[field] for field in accepted[key]} == accepted[key], "Replay changed exact accepted payload/provenance")
    for input_id, name in enumerate("ABC"):
        progress = run.command("progress-" + name, "fan-in-progress", configuration, name).stdout
        number = max((seq for (input_no, seq) in accepted if input_no == input_id), default=0)
        expected = "unsupported" if acknowledgment == "none" else str(0 if loss else number)
        check(progress == f"PROGRESS input={input_id} acknowledged={expected}\n",
              "A delivery gap certified skipped work, or None acquired a processing watermark")


def matrix_case(example, fixture, workspace, policy, acknowledgment, delivery):
    workspace.mkdir()
    configuration = write_configuration(fixture, workspace, policy, acknowledgment, delivery)
    run = Walkthrough(example, workspace)
    total = 6 if delivery == "allow_loss" else 3
    accepted = {}
    try:
        initialized = run.command("init", "fan-in-init", configuration)
        check(initialized.stdout == "FAN_IN initialized producers=3 queues=3 sources=1\n", "Wrong fan-in topology")
        feeds = []
        for input_id, name in enumerate("ABC"):
            count = total - 1 if input_id == 0 else total
            child = run.start("feed-" + name, "fan-in-feed", configuration, name, 1, count, "--hold")
            output = child.expect_ready(f"READY fan-in-feed input={input_id}")
            feeds.append(child)
            for row in sent_records(output):
                number = row["number"]
                check(row == dict(input=input_id, number=number, price=10000 + input_id * 100 + number,
                                  task=input_id + 2, incarnation=1, publication=number), "Original feed identity differs")
                accepted[input_id, number] = row
        check(len({child.process.pid for child in feeds}) == 3 and all(child.process.poll() is None for child in feeds),
              "Producers were not three independent simultaneously owned processes")
        # Only FeedA is replaced; the other established claims remain alive.
        feeds[0].kill()
        replacement = run.start("feed-A-replacement", "fan-in-feed", configuration, "A", total, 1, "--hold")
        replacement_output = replacement.expect_ready("READY fan-in-feed input=0")
        replacement_rows = sent_records(replacement_output)
        expected_last = dict(input=0, number=total, price=10000 + total, task=2, incarnation=2, publication=1)
        check(replacement_rows == [expected_last], "Replacement did not preserve Queue sequence under its new incarnation")
        accepted[0, total] = expected_last
        check(all(child.process.poll() is None for child in feeds[1:]), "Replacing FeedA disturbed another producer")
        first = 5 if delivery == "allow_loss" else 1
        per_input = 2 if delivery == "allow_loss" else 3
        held_gap = None
        if delivery == "allow_loss":
            original_consumer = run.start("consumer-gap", "fan-in-consume", configuration, 6, "--hold-gap")
            original_output = original_consumer.expect_ready("READY fan-in-gap")
            validate_lines(original_output, [CONSUMER_READY, GAP, r"READY fan-in-gap"], "Unsettled gap")
            held_gap = integers(original_output, "GAP ", GAP)
            check(len(held_gap) == 1, "Consumer did not hold exactly one gap")
            original_consumer.kill()
        output = run.command("consumer", "fan-in-consume", configuration, per_input * 3).stdout
        _, gaps = validate_consumption(output, accepted, acknowledgment, expected_order(policy, per_input),
                                       first, per_input * 3, 2 if held_gap else 1)
        expected_gaps = [dict(input=i, first=1, last=4) for i in range(3)] if held_gap else []
        check(sorted(gaps, key=lambda row: row["input"]) == expected_gaps, "Gap coverage differs from the K2 window")
        if held_gap:
            check(gaps[0] == held_gap[0], "Replacement changed the unsettled gap notification")
        replacement.kill()
        for child in feeds[1:]:
            child.kill()
        check_archive_and_progress(run, configuration, accepted, acknowledgment, bool(held_gap))
        print(f"Passed {policy} / {acknowledgment} / {delivery}: 3 producer Tasks, "
              f"{per_input * 3} deliveries, {len(gaps)} gaps; replay retained {len(accepted)} records.")
    finally:
        run.close()


def consumer_replacement(example, fixture, workspace, acknowledgment):
    """Kill before the first application action; Required and None both replay it."""
    workspace.mkdir()
    configuration = write_configuration(fixture, workspace, "round_robin", acknowledgment, "recover_from_log")
    run = Walkthrough(example, workspace)
    accepted = {}
    try:
        run.command("init", "fan-in-init", configuration)
        for input_id, name in enumerate("ABC"):
            for row in sent_records(run.command("feed-" + name, "fan-in-feed", configuration, name, 1, 3).stdout):
                accepted[input_id, row["number"]] = row
        original = run.start("consumer-original", "fan-in-consume", configuration, 9, "--hold-first")
        prefix = original.expect_ready("READY fan-in-before-process")
        validate_lines(prefix, [CONSUMER_READY, RECEIVED, r"READY fan-in-before-process"], "Pending consumer")
        first = integers(prefix, "RECEIVED ", RECEIVED)
        check(len(first) == 1 and first[0]["input"] == 0 and first[0]["number"] == 1,
              "Original consumer did not hold the first RoundRobin Tick")
        original.kill()
        output = run.command("consumer-replacement", "fan-in-consume", configuration, 9).stdout
        # Required retains its charged turn. None resets scheduling on reopening.
        expected = [1, 2, 0, 1, 2, 0, 1, 2, 0] if acknowledgment == "required" else [0, 1, 2] * 3
        delivered, gaps = validate_consumption(output, accepted, acknowledgment, expected, 1, 9, 2)
        repeated = next(row for row in delivered if row["input"] == 0 and row["number"] == 1)
        check(not gaps and repeated["publication"] == first[0]["publication"] and
              (repeated["issuance"] != first[0]["issuance"] if acknowledgment == "required" else repeated["issuance"] == 0),
              "Replacement changed the publication or reused an old processing token")
        check_archive_and_progress(run, configuration, accepted, acknowledgment, False)
        print(f"Passed consumer replacement / {acknowledgment}: retained publication, fresh claim, honest processing progress.")
    finally:
        run.close()


def capacity_case(example, fixture, workspace):
    """A non-loss Queue stops the producer at K2 instead of overwriting work."""
    workspace.mkdir()
    configuration = write_configuration(fixture, workspace, "round_robin", "required", "recover_from_log", ring=2)
    run = Walkthrough(example, workspace)
    try:
        run.command("init", "fan-in-init", configuration)
        rejected = run.command("feed-full", "fan-in-feed", configuration, "A", 1, 3, succeeds=False)
        accepted = {(0, row["number"]): row for row in sent_records(rejected.stdout)}
        check(len(accepted) == 2 and "pipeline.fan_in.send" in rejected.stderr,
              "The third publication did not stop at Queue capacity")
        consumed = run.command("consumer", "fan-in-consume", configuration, 2).stdout
        validate_consumption(consumed, accepted, "required", [0, 0], 1, 2, 1)
        check_archive_and_progress(run, configuration, accepted, "required", False)
        print("Passed K2 recover-from-log capacity: two accepted records remain deliverable/replayable.")
    finally:
        run.close()


def resume_after_prefix(example, fixture, workspace, acknowledgment):
    """A normal restart resumes ACKed progress; None may repeat retained input."""
    workspace.mkdir()
    configuration = write_configuration(fixture, workspace, "round_robin", acknowledgment, "recover_from_log")
    run = Walkthrough(example, workspace)
    accepted = {}
    try:
        run.command("init", "fan-in-init", configuration)
        for input_id, name in enumerate("ABC"):
            for row in sent_records(run.command("feed-" + name, "fan-in-feed", configuration, name, 1, 3).stdout):
                accepted[input_id, row["number"]] = row
        first = run.command("consumer-prefix", "fan-in-consume", configuration, 3).stdout
        validate_consumption(first, accepted, acknowledgment, [0, 1, 2], 1, 3, 1)
        count, start = (6, 2) if acknowledgment == "required" else (9, 1)
        resumed = run.command("consumer-resume", "fan-in-consume", configuration, count).stdout
        validate_consumption(resumed, accepted, acknowledgment, [0, 1, 2] * (count // 3), start, count, 2)
        check_archive_and_progress(run, configuration, accepted, acknowledgment, False)
        print(f"Passed completed-prefix restart / {acknowledgment}: first resumed Queue sequence {start}.")
    finally:
        run.close()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("example", type=Path)
    parser.add_argument("configuration", type=Path)
    parser.add_argument("--workspace", type=Path, help="new directory retaining TOML, Sessions and transcripts")
    parser.add_argument("--policy", choices=POLICIES, default="round_robin")
    parser.add_argument("--ack", choices=("required", "none"), default="required")
    parser.add_argument("--delivery", choices=("recover_from_log", "allow_loss"), default="recover_from_log")
    parser.add_argument("--matrix", action="store_true", help="qualify all 16 combinations plus replacement, restart and capacity")
    options = parser.parse_args()
    workspace = None
    success = False
    try:
        example, fixture = options.example.resolve(strict=True), options.configuration.resolve(strict=True)
        if options.workspace:
            workspace = options.workspace.absolute()
            check(not os.path.lexists(workspace), f"Workspace path already exists: {workspace}")
            workspace.mkdir()
        else:
            workspace = Path(tempfile.mkdtemp(prefix="angaria-native-fan-in-"))
        cases = [(policy, ack, delivery) for policy in POLICIES for ack in ("required", "none")
                 for delivery in ("recover_from_log", "allow_loss")] if options.matrix else [(options.policy, options.ack, options.delivery)]
        for number, (policy, ack, delivery) in enumerate(cases, 1):
            matrix_case(example, fixture, workspace / f"case-{number:02d}", policy, ack, delivery)
        if options.matrix:
            for ack in ("required", "none"):
                consumer_replacement(example, fixture, workspace / ("replacement-" + ack), ack)
                resume_after_prefix(example, fixture, workspace / ("resume-" + ack), ack)
            capacity_case(example, fixture, workspace / "capacity")
        print("Native fan-in passed.")
        success = True
        return 0
    except (OSError, RuntimeError, ValueError, UnicodeError, subprocess.TimeoutExpired) as error:
        print(f"native_fan_in: {error}", file=sys.stderr)
        return 1
    finally:
        if workspace is not None:
            if success and not options.workspace:
                shutil.rmtree(workspace)
            else:
                print(f"Workspace retained at {workspace}", file=sys.stderr)


if __name__ == "__main__":
    sys.exit(main())
