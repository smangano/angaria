#!/usr/bin/env python3
"""Run the bounded native five-process trading simulation."""

import argparse
from collections import Counter
from contextlib import ExitStack
from dataclasses import dataclass
import os
from pathlib import Path
import re
import selectors
import signal
import subprocess
import tempfile
import time


ROLES = ("MarketData", "Strategy", "Risk", "Exchange", "Audit")
DEADLINE_SECONDS = 10
QUOTE_CAPACITY = 2
PRODUCER_RECORDS = 16


def check(condition, message):
    if not condition:
        raise RuntimeError(message)


class Peer:
    """One independent application with a bounded, line-based control pipe."""

    def __init__(self, executable, configuration, role, trace, transcript):
        self.role = role
        self.transcript = transcript
        self.pending = bytearray()
        self.reported_bytes = 0
        self.finished = False
        self.process = subprocess.Popen(
            [str(executable), str(configuration), role, str(trace)],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, bufsize=0,
        )

    def save(self, data):
        with self.transcript.open("ab") as output:
            output.write(data)
        self.reported_bytes += len(data)
        check(self.reported_bytes <= 65536, f"{self.role} exceeded the walkthrough report bound")

    def report(self):
        deadline = time.monotonic() + DEADLINE_SECONDS
        with selectors.DefaultSelector() as selector:
            selector.register(self.process.stdout, selectors.EVENT_READ)
            while b"\n" not in self.pending:
                remaining = deadline - time.monotonic()
                check(remaining > 0 and selector.select(remaining),
                      f"Timed out waiting for {self.role}, see {self.transcript}")
                chunk = os.read(self.process.stdout.fileno(), 4096)
                check(chunk, f"{self.role} closed its report pipe, see {self.transcript}")
                self.save(chunk)
                self.pending.extend(chunk)
        line, _, rest = self.pending.partition(b"\n")
        self.pending = rest
        return line.decode("utf-8")

    def step(self, command):
        check(self.process.poll() is None, f"{self.role} has already stopped")
        request = (command + "\n").encode("utf-8")
        check(self.process.stdin.write(request) == len(request),
              f"Short control write to {self.role}")
        try:
            return self.report()
        except RuntimeError as error:
            raise RuntimeError(f"{self.role} command {command!r}: {error}") from error

    def wait(self, exit_code=None):
        if self.finished:
            return
        if self.process.stdin is not None:
            self.process.stdin.close()
            self.process.stdin = None
        output, _ = self.process.communicate(timeout=DEADLINE_SECONDS)
        self.finished = True
        self.save(output)
        if exit_code is not None:
            check(self.process.returncode == exit_code and not self.pending and not output,
                  f"{self.role} exited {self.process.returncode}, expected {exit_code}, see {self.transcript}")

    def kill(self):
        check(self.process.poll() is None, f"{self.role} exited before its deliberate interruption")
        self.process.kill()
        self.wait(-signal.SIGKILL)

    def close(self):
        if not self.finished:
            if self.process.poll() is None:
                self.process.kill()
            self.wait()


@dataclass(frozen=True)
class Publication:
    incarnation: int
    sequence: int


@dataclass(frozen=True)
class ExpectedDelivery:
    queue: str
    sequence: int
    kind: str
    order: int
    value: int
    publication: Publication


class Simulation:
    def __init__(self, executable, configuration, workspace, cleanup):
        self.executable = executable
        self.configuration = configuration
        self.trace = workspace / "audit-trace.txt"
        self.logs = workspace / "logs"
        self.logs.mkdir()
        self.cleanup = cleanup
        self.peers = {}
        self.queues = {}

    def initialize(self):
        transcript = self.logs / "setup.log"
        with transcript.open("xb") as output:
            setup = subprocess.run(
                [str(self.executable), str(self.configuration), "init"], stdin=subprocess.DEVNULL,
                stdout=output, stderr=subprocess.STDOUT, timeout=DEADLINE_SECONDS,
            )
        result = transcript.read_bytes()
        check(setup.returncode == 0 and result == b"INITIALIZED\n",
              f"Session setup failed: {result.decode('utf-8', errors='replace')}")
        for role in ROLES:
            self.start(role, 1)

    def start(self, role, incarnation):
        peer = Peer(self.executable, self.configuration, role, self.trace,
                    self.logs / f"{role}-{incarnation}.log")
        self.cleanup.callback(peer.close)
        ready = peer.report()
        check(ready == f"READY {role} {incarnation}", f"Unexpected {role} handshake: {ready!r}")
        self.peers[role] = peer

    def replace(self, role):
        self.peers[role].kill()
        self.start(role, 2)
        check(all(peer.process.poll() is None for peer in self.peers.values()),
              f"Replacing {role} disturbed another application")

    def step(self, role, command):
        return self.peers[role].step(command)

    def expect(self, role, command, expected):
        report = self.step(role, command)
        check(report == expected, f"{role} {command!r}: expected {expected!r}, got {report!r}")

    def outcome(self, role, command, status, routes, publication=None):
        report = self.step(role, command)
        fields = report.split()
        check(len(fields) == 4 + 3 * len(routes) and fields[:2] == ["OUTCOME", status],
              f"{role} {command!r}: expected {status} for {routes!r}, got {report!r}")
        identity = Publication(int(fields[2]), int(fields[3]))
        check(identity.incarnation > 0 and identity.sequence > 0,
              f"{role} issued an invalid publication identity: {report!r}")
        if publication is not None:
            check(identity == publication, f"{role} {command!r}: publication identity changed")
        for slot, (name, sequence, reason) in enumerate(routes):
            queue, actual, actual_reason = fields[4 + slot * 3:7 + slot * 3]
            number = int(queue)
            check(number > 0 and (name in self.queues or number not in self.queues.values()),
                  f"{role} {command!r}: invalid or duplicate Queue identity for {name}")
            known = self.queues.setdefault(name, number)
            check((number, int(actual), actual_reason) == (known, sequence, reason),
                  f"{role} {command!r}: wrong outcome for {name}: {report!r}")
        return identity

    def accepted(self, role, command, *sequences, publication=None):
        routes = [(name, number, "None") for name, number in sequences]
        return self.outcome(role, command, "Accepted", routes, publication)

    def delivery_report(self, event):
        return (f"DELIVERY {self.queues[event.queue]} {event.sequence} {event.kind} "
                f"{event.order} {event.value} {event.publication.incarnation} {event.publication.sequence}")

    def receive(self, role, event):
        self.expect(role, f"receive {role}Inputs", self.delivery_report(event))

    def acknowledge(self, role):
        self.expect(role, "ack", "ACK")

    def quotes(self, number, publication):
        for role in ("Strategy", "Risk"):
            event = ExpectedDelivery(f"{role}Quotes", number, "Quote", number, 100 + number, publication)
            self.receive(role, event)
            self.acknowledge(role)

    def publish_quote(self, number):
        return self.accepted("MarketData", f"quote {number}",
                             ("StrategyQuotes", number), ("RiskQuotes", number))

    def finish_order(self, number, publication, risk_holds_order=False):
        price = 100 + number
        if not risk_holds_order:
            self.receive("Risk", ExpectedDelivery("RiskOrders", number, "Order", number, price, publication))
        approved = number <= 2
        decision = self.accepted("Risk", "decide", ("RiskToAudit", number))
        events = [
            ExpectedDelivery("AuditOrders", number, "Order", number, price, publication),
            ExpectedDelivery("RiskToAudit", number, "Decision", number, int(approved), decision),
        ]
        if approved:
            routed = self.accepted("Risk", "approve", ("RiskToExchange", number))
        else:
            self.expect("Risk", "approve", "DECLINED")
        self.acknowledge("Risk")
        if approved:
            self.receive("Exchange", ExpectedDelivery("RiskToExchange", number, "Approved", number, price, routed))
            execution = self.accepted("Exchange", "execute",
                                      ("StrategyExecutions", number), ("AuditExecutions", number))
            self.acknowledge("Exchange")
            self.receive("Strategy",
                         ExpectedDelivery("StrategyExecutions", number, "Execution", number, price, execution))
            self.acknowledge("Strategy")
            events.append(ExpectedDelivery("AuditExecutions", number, "Execution", number, price, execution))
        else:
            self.expect("Exchange", "receive ExchangeInputs", "EMPTY")
            self.expect("Strategy", "receive StrategyInputs", "EMPTY")
        return events

    def audit(self, events):
        # Validate each Queue's own head without imposing an ordering between
        # independently published orders, decisions, and executions.
        heads = {self.queues[event.queue]: event for event in events}
        while heads:
            report = self.step("Audit", "receive AuditInputs")
            fields = report.split()
            check(len(fields) == 8 and fields[0] == "DELIVERY", f"Expected an Audit delivery, got {report!r}")
            event = heads.pop(int(fields[1]), None)
            check(event is not None and report == self.delivery_report(event),
                  f"Unexpected Audit delivery: {report!r}")
            self.expect("Audit", "record", "APPLIED")
            self.acknowledge("Audit")

    def orders(self, acceptance, *, before_first_order=None):
        quote = self.publish_quote(1)
        check(quote == Publication(1, 1), "Feed's first publication did not start its first claim")
        # Kill the publisher after acceptance, before either consumer has
        # received the quote. Its saved ID resolves under the replacement.
        self.replace("MarketData")
        self.accepted("MarketData", "status 1 1", ("StrategyQuotes", 1), ("RiskQuotes", 1), publication=quote)
        self.quotes(1, quote)
        if before_first_order is not None:
            before_first_order()
        first = self.accepted("Strategy", "order", ("AuditOrders", 1), ("RiskOrders", 1))
        first_audit = self.finish_order(1, first)

        quote = self.publish_quote(2)
        check(quote == Publication(2, 1), "Replacement Feed reused the old publication claim")
        self.quotes(2, quote)
        # Risk returned its one credit for order 1. Audit has not called
        # receive and still holds its one committed order slot.
        partial = acceptance == "partial"
        second = self.outcome("Strategy", "order", "Partial" if partial else "Rejected", (
            ("AuditOrders", 0, "QueueFull"),
            ("RiskOrders", 2, "None") if partial else ("RiskOrders", 0, "AcceptanceAborted"),
        ))
        if partial:
            self.receive("Risk", ExpectedDelivery("RiskOrders", 2, "Order", 2, 102, second))
        else:
            self.expect("Risk", "receive RiskInputs", "EMPTY")

        # Audit records the first effect and reports it before acknowledging.
        # Replacement receives the same order and checks the saved application
        # identity before either appending another effect or acknowledging it.
        first_order, *first_remaining = first_audit
        self.receive("Audit", first_order)
        self.expect("Audit", "record", "APPLIED")
        self.replace("Audit")
        self.receive("Audit", first_order)
        self.expect("Audit", "record", "DUPLICATE")
        self.acknowledge("Audit")
        self.audit(first_remaining)

        retry = (f"retry-order {second.incarnation} {second.sequence} {self.queues['AuditOrders']}"
                 if partial else "repeat-order")
        second_routes = (("AuditOrders", 2), ("RiskOrders", 2))
        self.accepted("Strategy", retry, *second_routes, publication=second)
        if partial:
            # A no-op repeat leaves both Queue sequences intact even while
            # Audit's one available credit is occupied by the original retry.
            self.accepted("Strategy", retry, *second_routes, publication=second)
        self.accepted("Strategy", f"status {second.incarnation} {second.sequence}",
                      *second_routes, publication=second)
        second_audit = self.finish_order(2, second, risk_holds_order=partial)
        self.audit(second_audit)

        self.quotes(3, self.publish_quote(3))
        third = self.accepted("Strategy", "order", ("AuditOrders", 3), ("RiskOrders", 3))
        third_audit = self.finish_order(3, third)
        self.audit(third_audit)
        return first_audit + second_audit + third_audit

    def fill_quote_log(self, delivery):
        next_number = 4
        if delivery == "allow_loss":
            # Publish five quotes before either consumer returns. Each
            # two-slot freshness window skips three and delivers its anchor
            # and newest quote with their original Queue sequences.
            burst = {number: self.publish_quote(number) for number in range(4, 9)}
            first, last = min(burst), max(burst)
            for role in ("Strategy", "Risk"):
                queue = self.queues[f"{role}Quotes"]
                self.expect(role, f"receive {role}Inputs", f"GAP {queue} {first} {last - QUOTE_CAPACITY}")
            for number in range(last - QUOTE_CAPACITY + 1, last + 1):
                self.quotes(number, burst[number])
            next_number = last + 1
        for number in range(next_number, PRODUCER_RECORDS + 1):
            self.quotes(number, self.publish_quote(number))
        # Both reliable routes now have returned credit. This failure is the
        # producer's independent record quota, and retained lookup still works.
        self.expect("MarketData", f"quote {PRODUCER_RECORDS + 1}", f"LOG_FULL 2 {PRODUCER_RECORDS}")
        self.accepted("MarketData", "status 1 1", ("StrategyQuotes", 1), ("RiskQuotes", 1),
                      publication=Publication(1, 1))
        for role in ROLES[1:]:
            self.expect(role, f"receive {role}Inputs", "EMPTY")

    def finish(self, events):
        for peer in self.peers.values():
            peer.wait(0)
        lines = self.trace.read_text(encoding="utf-8").splitlines()
        expected = Counter(f"{item.kind} {item.order} {item.value}" for item in events)
        check(Counter(lines) == expected, f"Audit application effects changed: {lines!r}")
        return len(lines)


def configure(template, target, acceptance, quotes, selection):
    contents = template.read_text(encoding="utf-8")
    for key, value, marker, expected in (
        ("acceptance", acceptance, "Order acceptance", 1),
        ("delivery", quotes, "Quote delivery", 2),
        ("selection", selection, "Source selection", 1),
    ):
        pattern = rf'^{key} = "[a-z_]+" # {marker}$'
        contents, count = re.subn(pattern, f'{key} = "{value}" # {marker}', contents, flags=re.MULTILINE)
        check(count == expected, f"Expected {expected} {marker.lower()} settings in {template}, found {count}")
    target.write_text(contents, encoding="utf-8")


def run(executable, template, workspace, options):
    configuration = workspace / "settings.toml"
    configure(template, configuration, options.acceptance, options.quotes, options.selection)
    with ExitStack() as cleanup:
        simulation = Simulation(executable, configuration, workspace, cleanup)
        simulation.initialize()
        audit_events = simulation.orders(options.acceptance)
        simulation.fill_quote_log(options.quotes)
        audited = simulation.finish(audit_events)
    print(f"Verified {PRODUCER_RECORDS} quotes, 3 orders, 2 executions, and {audited} unique audit effects.")
    print(f"Policies: {options.acceptance}, {options.quotes} quotes, {options.selection} selection.")
    print("Verified credit-full recovery, producer and consumer replacement, ring reuse, and LogFull.")
    if options.quotes == "allow_loss":
        print("Verified both quote gaps cover Queue sequences 4 through 6.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="built angaria_primer_22_trading binary")
    parser.add_argument("settings", type=Path, help="trading example TOML template")
    parser.add_argument("--acceptance", choices=("all_destinations", "partial"), default="all_destinations")
    parser.add_argument("--quotes", choices=("recover_from_log", "allow_loss"), default="recover_from_log")
    parser.add_argument("--selection", choices=("strict", "fair"), default="strict")
    parser.add_argument("--workspace", type=Path, help="fresh directory for retained settings, trace, and logs")
    options = parser.parse_args()
    try:
        executable = options.executable.resolve(strict=True)
        template = options.settings.resolve(strict=True)
        if options.workspace is not None:
            options.workspace.mkdir(parents=True)
            run(executable, template, options.workspace.resolve(), options)
        else:
            with tempfile.TemporaryDirectory(prefix="angaria-trading-") as temporary:
                run(executable, template, Path(temporary), options)
    except (OSError, RuntimeError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
