#!/usr/bin/env python3
"""Run the primer programs and their independent-process ownership walkthrough."""

# These are current format-5 public API examples. They configure connections and open
# endpoints. Lesson 14 adds direct Queue acceptance and retained outcome lookup;
# lesson 15 receives, releases, copies, acknowledges, and closes Sources. Lesson
# 21 demonstrates that a single full Queue blocks all routes in a publication.
import argparse
import os
from pathlib import Path
import selectors
import shutil
import subprocess
import sys
import tempfile
import time


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


def command(executable, *arguments, succeeds=True):
    result = subprocess.run(
        [str(executable), *map(str, arguments)],
        stdin=subprocess.DEVNULL,
        capture_output=True,
        text=True,
        timeout=5,
    )
    check(
        (result.returncode == 0) == succeeds,
        f"{executable.name} {arguments!r} exited {result.returncode}: "
        f"stdout={result.stdout!r}, stderr={result.stderr!r}",
    )
    return result.stdout + result.stderr


def expect_ready(process, role, incarnation):
    # Wait for the program's flushed handshake rather than guessing how long
    # initialization takes. READY occurs after the role owns its Task claim;
    # this metadata-only lesson deliberately opens no messaging endpoints.
    expected = f"READY {role} incarnation={incarnation}".encode()
    deadline = time.monotonic() + 5
    received = b""
    with selectors.DefaultSelector() as selector:
        selector.register(process.stdout, selectors.EVENT_READ)
        while expected not in received.splitlines():
            remaining = deadline - time.monotonic()
            check(
                remaining > 0 and selector.select(remaining),
                f"Timed out waiting for {expected!r}; received {received!r}",
            )
            chunk = os.read(process.stdout.fileno(), 4096)
            check(chunk, f"Process closed before {expected!r}; received {received!r}")
            received += chunk
            check(len(received) <= 16384, "Unexpectedly large role output")
    check(process.poll() is None, f"{role} closed instead of holding its claim")


def finish(process):
    output, _ = process.communicate(input=b"\n", timeout=5)
    check(process.returncode == 0, f"Role exited {process.returncode}: {output!r}")


def simple_examples(executables, workspace):
    expected = (
        ("Created Session: First session", "Task capacity: 8"),
        ("Expected Conflict:", "Expected ReadOnlyRegistry:", "Consumer replacement incarnation: 2"),
        ("Quote v1 Fields: PriceTicks Quantity", "Quote v2 Fields: PriceTicks Quantity Instrument", "Expected SchemaConflict:"),
        ("Active Queue: FeedToConsumer", "Source member count: 1", "Setup only:"),
        ("QuoteUpdates destinations: 2 -> 1", "No messages were sent;"),
    )
    for number, (executable, markers) in enumerate(zip(executables, expected), start=1):
        session = workspace / f"lesson-{number}"
        output = command(executable, session)
        for marker in markers:
            check(marker in output, f"{executable.name} did not demonstrate {marker!r}: {output!r}")

        # Readers may accidentally repeat a command. Every creating example
        # must refuse the existing path and preserve the saved Session bytes.
        log = session / "session.ang"
        original = log.read_bytes()
        retry = command(executable, session, succeeds=False)
        check("Conflict" in retry, f"Existing Session did not report Conflict: {retry!r}")
        check(log.read_bytes() == original, f"{executable.name} changed an existing Session")


def process_example(executable, session):
    processes = []

    def start(role, incarnation):
        process = subprocess.Popen(
            [str(executable), role, str(session), "--hold"],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            bufsize=0,
        )
        processes.append(process)
        expect_ready(process, role, incarnation)
        return process

    try:
        command(executable, "init", session)
        offline = command(executable, "inspect", session)
        for marker in ("Feed attached=no", "Strategy attached=no", "StrategyInputs members=1"):
            check(marker in offline, f"Unexpected initial inspection: {offline!r}")

        consumer = start("consumer", 1)
        producer = start("producer", 1)
        attached = command(executable, "inspect", session)
        for marker in ("Feed attached=yes incarnation=1", "Strategy attached=yes incarnation=1"):
            check(marker in attached, f"Inspector did not find the held claims: {attached!r}")
        for role in ("producer", "consumer"):
            busy = command(executable, role, session, succeeds=False)
            check("OwnershipBusy" in busy, f"Second {role} did not report OwnershipBusy: {busy!r}")

        # Closing the producer's Task claim permits a new incarnation,
        # while the original consumer remains attached independently.
        finish(producer)
        replacement = command(executable, "producer", session)
        check("READY producer incarnation=2" in replacement, f"Unexpected replacement: {replacement!r}")

        # Terminate only a child created by this walkthrough. The native claim
        # lock must also permit replacement after an ungraceful process exit.
        crashed = start("producer", 3)
        crashed.kill()
        crashed.wait(timeout=5)
        recovered = command(executable, "producer", session)
        check("READY producer incarnation=4" in recovered, f"Unexpected crash replacement: {recovered!r}")
        check(consumer.poll() is None, "Producer restart disturbed the independent consumer")
        finish(consumer)

        final = command(executable, "inspect", session)
        for marker in ("Feed attached=no incarnation=4", "Strategy attached=no incarnation=1"):
            check(marker in final, f"Unexpected final inspection: {final!r}")
    finally:
        for process in processes:
            if process.poll() is None:
                process.kill()
            process.wait(timeout=5)
            for stream in (process.stdin, process.stdout):
                stream.close()


def configuration_example(executable, fixture, workspace):
    # Copy the documented file unchanged. Its relative Session directory must
    # be resolved beside the copied TOML, independently of this script's cwd.
    directory = workspace / "configuration"
    directory.mkdir()
    configuration = directory / "configuration.toml"
    shutil.copyfile(fixture, configuration)
    output = command(executable, configuration, "Setup")
    for marker in (
        "Created from TOML: Primer configuration",
        "Creator: Setup",
        "Source members: 1",
        "Quote v1 Fields: 2",
        "Connection active=yes",
        "Reattached from TOML; creator attached=no",
    ):
        check(marker in output, f"TOML lesson did not demonstrate {marker!r}: {output!r}")
    log = directory / "primer-session" / "session.ang"
    original = log.read_bytes()
    retry = command(executable, configuration, "Setup", succeeds=False)
    check("Conflict" in retry, f"Repeated file-based creation did not report Conflict: {retry!r}")
    check(log.read_bytes() == original, "TOML lesson changed an existing Session")


def direct_send_example(executable, workspace):
    session = workspace / "direct-send"
    output = command(executable, session)
    for marker in (
        "Accepted quote while Strategy is offline.",
        "Identical repeat: accepted once.",
        "Different bytes with the same ID: Conflict.",
        "Unused issued ID: rejected, no destinations.",
        "Replacement Feed incarnation: 2",
        "Earlier incarnation's acceptance remains queryable.",
        "Acceptance records Queue entry; consumer processing is a later step.",
    ):
        check(marker in output.splitlines(), f"Direct-send lesson omitted {marker!r}: {output!r}")
    log = session / "session.ang"
    original = log.read_bytes()
    retry = command(executable, session, succeeds=False)
    check("Conflict" in retry, f"Repeated direct-send creation did not report Conflict: {retry!r}")
    check(log.read_bytes() == original, "Direct-send lesson changed an existing Session")


def receive_example(executable, workspace):
    session = workspace / "receive"
    output = command(executable, session)
    for marker in (
        "Received oldest retained Queue sequence: 1",
        "Release redelivered the same publication with a new token.",
        "Closing before acknowledgment allows redelivery.",
        "Final receive: timeout.",
        "Saved copy after all handles close: PriceTicks=12345",
        "Saved header kept every delivery field.",
    ):
        check(marker in output.splitlines(), f"Receive lesson omitted {marker!r}: {output!r}")
    log = session / "session.ang"
    original = log.read_bytes()
    retry = command(executable, session, succeeds=False)
    check("Conflict" in retry, f"Repeated receive creation did not report Conflict: {retry!r}")
    check(log.read_bytes() == original, "Receive lesson changed an existing Session")


def unacknowledged_example(executable, fixture, workspace):
    directory = workspace / "unacknowledged"
    directory.mkdir()
    configuration = directory / "settings.toml"
    shutil.copyfile(fixture, configuration)
    output = command(executable, configuration)
    for marker in (
        "Configured acknowledgment: none; accepted messages remain recorded.",
        "Unacknowledged receive: Queue sequence 1.",
        "A MessageView has no acknowledgment token.",
        "Owning copy preserves every header field.",
        "Reopening can replay the same unacknowledged publication.",
        "Saved copy after all handles close: PriceTicks=12345",
    ):
        check(marker in output.splitlines(), f"Unacknowledged lesson omitted {marker!r}: {output!r}")
    log = directory / "unacknowledged-session" / "session.ang"
    original = log.read_bytes()
    retry = command(executable, configuration, succeeds=False)
    check("Conflict" in retry, f"Repeated unacknowledged creation did not report Conflict: {retry!r}")
    check(log.read_bytes() == original, "Unacknowledged lesson changed an existing Session")


def source_selection_example(executable, workspace):
    # The fixed backlog and seed give each supported policy its own order.
    for policy, expected in (("round_robin", "Quotes,Trades,Quotes,Trades,Quotes,Trades"),
                             ("strict", "Trades,Trades,Trades,Quotes,Quotes,Quotes"),
                             ("fair", "Trades,Trades,Quotes,Trades,Quotes,Quotes"),
                             ("weighted_random", "Trades,Quotes,Trades,Trades,Quotes,Quotes")):
        session = workspace / ("selection-" + policy)
        output = command(executable, session, policy)
        check("Selection " + policy + ": " + expected in output,
              f"Source selection lesson did not demonstrate {policy}: {output!r}")
        check("Reopened Source: continued after each Queue's acknowledged prefix." in output,
              "Source selection lesson did not complete its restart sequence")
        original = (session / "session.ang").read_bytes()
        retry = command(executable, session, policy, succeeds=False)
        check("Conflict" in retry, "Repeated selection lesson must preserve the existing Session")
        check((session / "session.ang").read_bytes() == original,
              "Selection lesson changed an existing Session")


def allowed_loss_example(executable, fixture, workspace):
    for mode in ("required", "none"):
        directory = workspace / ("allowed-loss-" + mode)
        directory.mkdir()
        configuration = directory / "settings.toml"
        text = fixture.read_text().replace('acknowledgment = "required"',
                                           'acknowledgment = "' + mode + '"')
        configuration.write_text(text)
        output = command(executable, configuration)
        for marker in (
            "Accepted 6 messages with a delivery window of 2.",
            "Gap: Queue sequences 1..4.",
            "Reopening repeats the unsettled gap.",
            "Delivery: Queue sequence 5, value 105.",
            "Delivery: Queue sequence 6, value 106.",
            "Replay retains all 6 accepted messages.",
            "Conservative acknowledged prefix: 0." if mode == "required" else
            "Unacknowledged delivery: no processing certificate.",
        ):
            check(marker in output.splitlines(), f"Allowed-loss lesson omitted {marker!r}: {output!r}")
        log = directory / "allowed-loss-session" / "session.ang"
        original = log.read_bytes()
        retry = command(executable, configuration, succeeds=False)
        check("Conflict" in retry, "Repeated allowed-loss creation must preserve the existing Session")
        check(log.read_bytes() == original, "Allowed-loss lesson changed an existing Session")


def publishing_example(executable, fixture, workspace):
    fixture_text = fixture.read_text()
    check('acceptance = "all_destinations"' in fixture_text, "Publishing fixture needs explicit acceptance")
    for policy, result, repeat in (
        ("all_destinations", "Audit is full. The second Tick reached neither Queue.",
         "After Audit returns credit, the same ID reaches both Queues at sequence 2."),
        ("partial", "Audit is full. Strategy accepted the second Tick at Queue sequence 2.",
         "Lookup and repeated publish report the same Partial outcome. Audit received no second Tick."),
    ):
        directory = workspace / f"publishing-{policy}"
        directory.mkdir()
        configuration = directory / "settings.toml"
        configuration.write_text(fixture_text.replace('acceptance = "all_destinations"', f'acceptance = "{policy}"'))
        output = command(executable, configuration)
        retry_markers = (
            "Explicit retry delivered the original second Tick to Audit at Queue sequence 2.",
            "Repeating the retry returns both accepted outcomes at their existing sequences.",
        ) if policy == "partial" else ()
        for marker in ("Published one Tick to Audit and Strategy at Queue sequence 1.", result, repeat, *retry_markers):
            check(marker in output.splitlines(), f"Publishing lesson omitted {marker!r}: {output!r}")
        log = directory / "publishing-session" / "session.ang"
        original = log.read_bytes()
        retry = command(executable, configuration, succeeds=False)
        check("Conflict" in retry, "Repeated Publishing creation must preserve the existing Session")
        check(log.read_bytes() == original, "Publishing lesson changed an existing Session")


def trading_initialization(executable, fixture, workspace):
    # The coordinator has its own tests for both live five-role scenarios.
    # Check that the learner's setup command preserves a previously run Session.
    directory = workspace / "trading"
    directory.mkdir()
    configuration = directory / "settings.toml"
    shutil.copyfile(fixture, configuration)
    output = command(executable, configuration, "init")
    check(output.strip() == "INITIALIZED", f"Unexpected trading setup output: {output!r}")
    log = directory / "trading-session" / "session.ang"
    original = log.read_bytes()
    retry = command(executable, configuration, "init", succeeds=False)
    check("Conflict" in retry, "Repeated trading setup must preserve the existing Session")
    check(log.read_bytes() == original, "Trading setup changed an existing Session")


def bounded_bytes_example(executable, fixture, workspace):
    directory = workspace / "bounded-bytes"
    directory.mkdir()
    configuration = directory / "settings.toml"
    shutil.copyfile(fixture, configuration)
    output = command(executable, configuration)
    for marker in (
        "Rejected 9 bytes with PayloadTooLarge.",
        "Received 3 and 8 bytes. The owning copy still has 3 bytes.",
        "Replayed the exact 3-byte and 8-byte frames.",
    ):
        check(marker in output.splitlines(), f"Bounded byte lesson omitted {marker!r}: {output!r}")


def cancelable_receive_example(executable, fixture, workspace):
    configuration_text = fixture.read_text()
    policies = ("spin", "eventfd") if sys.platform.startswith("linux") else ("spin",)
    for policy in policies:
        directory = workspace / f"cancelable-{policy}"
        directory.mkdir()
        settings = directory / "settings.toml"
        settings.write_text(configuration_text.replace('wait = "spin"', f'wait = "{policy}"'))
        output = command(executable, settings)
        for marker in (
            "One Source received frames from both Queues.",
            "Shutdown cancelled the receive.",
            "Joined the worker and closed the Source.",
        ):
            check(marker in output.splitlines(), f"{policy} receive lesson omitted {marker!r}: {output!r}")


def producer_credit_wait_example(executable, fixture, workspace):
    configuration_text = fixture.read_text()
    policies = ("spin", "eventfd") if sys.platform.startswith("linux") else ("spin",)
    for policy in policies:
        directory = workspace / f"credit-wait-{policy}"
        directory.mkdir()
        settings = directory / "settings.toml"
        settings.write_text(configuration_text.replace('wait = "spin"', f'wait = "{policy}"'))
        output = command(executable, settings)
        for marker in (
            "The full Queue wait returned SendTimeout.",
            "The stop token returned Cancelled.",
            "After receive returned credit, the same ID delivered frame 2.",
        ):
            check(marker in output.splitlines(), f"{policy} credit wait lesson omitted {marker!r}: {output!r}")


def producer_capacity_example(executable, fixture, workspace):
    directory = workspace / "producer-capacity"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Telemetry has 1 of 2 records and 3904 bytes remaining.",
        "Orders were delivered while the telemetry Queue was full and after telemetry returned LogFull.",
    ):
        check(marker in output.splitlines(), f"Producer capacity lesson omitted {marker!r}: {output!r}")


def ephemeral_queue_example(executable, fixture, workspace):
    directory = workspace / "ephemeral-queue"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "QueueFull left frame 2 unaccepted.",
        "Borrowing frame 1 kept the Queue full.",
        "The next receive returned the credit. Retrying delivered frame 2.",
        "An owning copy still held frame 1 after both endpoints closed.",
    ):
        check(marker in output.splitlines(), f"Ephemeral Queue lesson omitted {marker!r}: {output!r}")


def segmented_recording_example(executable, fixture, workspace):
    directory = workspace / "segmented-recording"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    marker = "The archive replayed three frames after the writer closed."
    check(marker in output.splitlines(), f"Segmented recording lesson omitted {marker!r}: {output!r}")


def disk_limited_recording_example(executable, fixture, workspace):
    directory = workspace / "disk-limited-recording"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in ("Twelve frames passed through one Queue slot and stayed on disk.",
                   "After reopening, the archive replayed the first consumed frame."):
        check(marker in output.splitlines(), f"Disk-limited recording lesson omitted {marker!r}: {output!r}")


def recorded_retention_example(executable, fixture, workspace):
    directory = workspace / "recorded-retention"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "The open Source and frozen archive each returned OwnershipBusy when reclaiming.",
        "Reclaimed frames 1 and 2. The oldest publication now returns HistoryUnavailable.",
        "The reopened Source and the new archive both start at frame 3.",
    ):
        check(marker in output.splitlines(), f"Recorded retention lesson omitted {marker!r}: {output!r}")


def queue_profiles_example(executable, fixture, workspace):
    directory = workspace / "queue-profiles"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Telemetry returned QueueFull while its consumer was stalled.",
        "The recorded order arrived while telemetry was full.",
        "After the endpoints closed, the archive replayed the order as its only record.",
    ):
        check(marker in output.splitlines(), f"Queue profiles lesson omitted {marker!r}: {output!r}")


def labeled_payloads_example(executable, fixture, workspace):
    directory = workspace / "labeled-payloads"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Received FIX TagValue (73 bytes).",
        "Received SBE (12 bytes).",
        "Replay preserved both payload labels, lengths, and bytes.",
    ):
        check(marker in output.splitlines(), f"Labeled payloads lesson omitted {marker!r}: {output!r}")


def scalar_formats_example(executable, fixture, workspace):
    directory = workspace / "scalar-formats"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Round-tripped 9 Fields in 116 Binary bytes.",
        "Local clock counts 795 minutes since midnight, with UTC offset +330 minutes.",
        "Sequence is 42.",
        "February 30 returned InvalidArgument.",
    ):
        check(marker in output.splitlines(), f"Scalar formats lesson omitted {marker!r}: {output!r}")


def compound_fields_example(executable, fixture, workspace):
    directory = workspace / "compound-fields"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Round-tripped three readings, one status tuple, and 2 history rows in 24 Binary bytes.",
        "An empty history group uses 24 Binary bytes for the same message.",
        "Four history rows returned InvalidArgument.",
    ):
        check(marker in output.splitlines(), f"Compound Fields lesson omitted {marker!r}: {output!r}")


def text_pools_example(executable, fixture, workspace):
    directory = workspace / "text-pools"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Repeating the symbol reused its reference.",
        "Round-tripped pooled UTF-8 text in 12 Binary bytes after attachment.",
        "A second distinct symbol returned CapacityExceeded.",
    ):
        check(marker in output.splitlines(), f"Text pools lesson omitted {marker!r}: {output!r}")


def field_constraints_example(executable, fixture, workspace):
    directory = workspace / "field-constraints"
    directory.mkdir()
    settings = directory / "settings.toml"
    shutil.copyfile(fixture, settings)
    output = command(executable, settings)
    for marker in (
        "Built the 16-bit flags mask 0x0081.",
        "Round-tripped BOND at 125 ticks in 14 Binary bytes.",
        "An out-of-range price returned InvalidArgument.",
        "A lowercase quote code returned InvalidArgument.",
    ):
        check(marker in output.splitlines(), f"Field constraints lesson omitted {marker!r}: {output!r}")


def serialize_payloads_example(executable):
    output = command(executable)
    expected = [
        'JSON ["R<&1",[[[20,true]],[[21,false]]]]',
        "Round-tripped JSON.",
        "Round-tripped XML.",
        "Round-tripped CSV.",
        "Round-tripped text.",
        "A sample without its ready flag returned InvalidArgument.",
    ]
    check(output.splitlines() == expected, f"Unexpected serialization lesson output: {output!r}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("examples", type=Path, nargs=7, help="primer executables in lesson order")
    parser.add_argument("configuration", type=Path, help="lesson 7 TOML fixture")
    parser.add_argument("direct_send", type=Path, help="lesson 14 direct-send executable")
    parser.add_argument("receive", type=Path, help="lesson 15 receive executable")
    parser.add_argument("unacknowledged", type=Path, help="lesson 16 unacknowledged executable")
    parser.add_argument("unacknowledged_configuration", type=Path, help="lesson 16 TOML fixture")
    parser.add_argument("source_selection", type=Path, help="lesson 19 multi-input selection executable")
    parser.add_argument("allowed_loss", type=Path, help="lesson 20 allowed-loss executable")
    parser.add_argument("allowed_loss_configuration", type=Path, help="lesson 20 TOML fixture")
    parser.add_argument("publishing", type=Path, help="lesson 21 Publishing executable")
    parser.add_argument("publishing_configuration", type=Path, help="lesson 21 TOML fixture")
    parser.add_argument("trading", type=Path, help="lesson 22 trading simulator")
    parser.add_argument("trading_configuration", type=Path, help="lesson 22 TOML fixture")
    parser.add_argument("bounded_bytes", type=Path, help="lesson 23 bounded byte executable")
    parser.add_argument("bounded_bytes_configuration", type=Path, help="lesson 23 TOML fixture")
    parser.add_argument("cancelable_receive", type=Path, help="lesson 24 cancelable receive executable")
    parser.add_argument("cancelable_receive_configuration", type=Path, help="lesson 24 TOML fixture")
    parser.add_argument("producer_credit_wait", type=Path, help="lesson 25 producer credit wait executable")
    parser.add_argument("producer_credit_wait_configuration", type=Path, help="lesson 25 TOML fixture")
    parser.add_argument("producer_capacity", type=Path, help="lesson 26 producer capacity executable")
    parser.add_argument("producer_capacity_configuration", type=Path, help="lesson 26 TOML fixture")
    parser.add_argument("ephemeral_queue", type=Path, help="lesson 27 ephemeral Queue executable")
    parser.add_argument("ephemeral_queue_configuration", type=Path, help="lesson 27 TOML fixture")
    parser.add_argument("segmented_recording", type=Path, help="lesson 28 segmented recording executable")
    parser.add_argument("segmented_recording_configuration", type=Path, help="lesson 28 TOML fixture")
    parser.add_argument("disk_limited_recording", type=Path, help="lesson 29 disk-limited recording executable")
    parser.add_argument("disk_limited_recording_configuration", type=Path, help="lesson 29 TOML fixture")
    parser.add_argument("recorded_retention", type=Path, help="lesson 30 recorded retention executable")
    parser.add_argument("recorded_retention_configuration", type=Path, help="lesson 30 TOML fixture")
    parser.add_argument("queue_profiles", type=Path, help="lesson 31 Queue profiles executable")
    parser.add_argument("queue_profiles_configuration", type=Path, help="lesson 31 TOML fixture")
    parser.add_argument("labeled_payloads", type=Path, help="lesson 32 labeled payloads executable")
    parser.add_argument("labeled_payloads_configuration", type=Path, help="lesson 32 TOML fixture")
    parser.add_argument("scalar_formats", type=Path, help="lesson 33 scalar formats executable")
    parser.add_argument("scalar_formats_configuration", type=Path, help="lesson 33 TOML fixture")
    parser.add_argument("compound_fields", type=Path, help="lesson 34 compound Fields executable")
    parser.add_argument("compound_fields_configuration", type=Path, help="lesson 34 TOML fixture")
    parser.add_argument("text_pools", type=Path, help="lesson 35 shared text executable")
    parser.add_argument("text_pools_configuration", type=Path, help="lesson 35 TOML fixture")
    parser.add_argument("field_constraints", type=Path, help="lesson 36 Field constraints executable")
    parser.add_argument("field_constraints_configuration", type=Path, help="lesson 36 TOML fixture")
    parser.add_argument("serialize_payloads", type=Path, help="lesson 37 serialization executable")
    arguments = parser.parse_args()
    executables = [path.resolve() for path in arguments.examples]
    try:
        with tempfile.TemporaryDirectory(prefix="angaria-primer-") as root:
            workspace = Path(root)
            simple_examples(executables[:5], workspace)
            process_example(executables[5], workspace / "processes")
            configuration_example(executables[6], arguments.configuration.resolve(), workspace)
            direct_send_example(arguments.direct_send.resolve(), workspace)
            receive_example(arguments.receive.resolve(), workspace)
            unacknowledged_example(arguments.unacknowledged.resolve(), arguments.unacknowledged_configuration.resolve(), workspace)
            source_selection_example(arguments.source_selection.resolve(), workspace)
            allowed_loss_example(arguments.allowed_loss.resolve(), arguments.allowed_loss_configuration.resolve(), workspace)
            publishing_example(arguments.publishing.resolve(), arguments.publishing_configuration.resolve(), workspace)
            trading_initialization(arguments.trading.resolve(), arguments.trading_configuration.resolve(), workspace)
            bounded_bytes_example(arguments.bounded_bytes.resolve(), arguments.bounded_bytes_configuration.resolve(), workspace)
            cancelable_receive_example(arguments.cancelable_receive.resolve(), arguments.cancelable_receive_configuration.resolve(), workspace)
            producer_credit_wait_example(arguments.producer_credit_wait.resolve(), arguments.producer_credit_wait_configuration.resolve(), workspace)
            producer_capacity_example(arguments.producer_capacity.resolve(), arguments.producer_capacity_configuration.resolve(), workspace)
            ephemeral_queue_example(arguments.ephemeral_queue.resolve(), arguments.ephemeral_queue_configuration.resolve(), workspace)
            segmented_recording_example(arguments.segmented_recording.resolve(), arguments.segmented_recording_configuration.resolve(), workspace)
            disk_limited_recording_example(arguments.disk_limited_recording.resolve(),
                                           arguments.disk_limited_recording_configuration.resolve(), workspace)
            recorded_retention_example(arguments.recorded_retention.resolve(),
                                       arguments.recorded_retention_configuration.resolve(), workspace)
            queue_profiles_example(arguments.queue_profiles.resolve(), arguments.queue_profiles_configuration.resolve(), workspace)
            labeled_payloads_example(arguments.labeled_payloads.resolve(),
                                     arguments.labeled_payloads_configuration.resolve(), workspace)
            scalar_formats_example(arguments.scalar_formats.resolve(),
                                   arguments.scalar_formats_configuration.resolve(), workspace)
            compound_fields_example(arguments.compound_fields.resolve(),
                                      arguments.compound_fields_configuration.resolve(), workspace)
            text_pools_example(arguments.text_pools.resolve(),
                               arguments.text_pools_configuration.resolve(), workspace)
            field_constraints_example(arguments.field_constraints.resolve(),
                                      arguments.field_constraints_configuration.resolve(), workspace)
            serialize_payloads_example(arguments.serialize_payloads.resolve())
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        print(f"primer_examples: {error}", file=sys.stderr)
        return 1
    print("Primer examples passed, including recorded and ephemeral Queues in one Session.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
