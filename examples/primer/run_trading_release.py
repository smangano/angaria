#!/usr/bin/env python3
"""Run the five-process trading walkthrough with a bounded telemetry feed."""

import argparse
from contextlib import ExitStack
from pathlib import Path
import re
import subprocess
import tempfile
import time

from run_trading import DEADLINE_SECONDS, PRODUCER_RECORDS, ROLES, Simulation, check, configure


def rows(output, kind):
    prefix = kind + "\t"
    return [
        dict(column.split("=", 1) for column in line[len(prefix):].split("\t"))
        for line in output.splitlines()
        if line.startswith(prefix)
    ]


class ReleaseSimulation(Simulation):
    def __init__(self, executable, inspector, configuration, workspace, cleanup):
        super().__init__(executable, configuration, workspace, cleanup)
        self.inspector = inspector
        self.session = workspace / "trading-session"

    def inspect(self, name, command, *arguments, error=None):
        # Keep separate files for observations and diagnostics, including an
        # expected error or an unexpected timeout from the operator process.
        stdout = self.logs / f"{name}.stdout"
        stderr = self.logs / f"{name}.stderr"
        with stdout.open("xb") as output, stderr.open("xb") as diagnostics:
            result = subprocess.run(
                [str(self.inspector), command, str(self.session), *map(str, arguments)],
                stdin=subprocess.DEVNULL, stdout=output, stderr=diagnostics, timeout=DEADLINE_SECONDS,
            )
        text = stdout.read_text(encoding="utf-8")
        diagnostic = stderr.read_text(encoding="utf-8")
        if error is None:
            check(result.returncode == 0 and not diagnostic,
                  f"{name} failed with exit {result.returncode}, see {stderr}")
        else:
            check(result.returncode == 1 and diagnostic.startswith(error + " at ") and not text,
                  f"{name} did not report {error}, see {stderr}")
        return text

    def telemetry_pressure(self, label, *, returned):
        report, = rows(self.inspect(label, "--queue-pressure", "TelemetryFeed"), "QUEUE_PRESSURE")
        expected = {
            "delivery": "ephemeral",
            "ring_capacity": "1",
            "accepted_sequence": "1",
            "returned_sequence": str(returned),
            "unreturned": str(1 - returned),
            "available_credits": str(returned),
        }
        check(all(report.get(key) == value for key, value in expected.items()),
              f"Unexpected telemetry pressure at {label}: {report!r}")

    def fill_telemetry(self):
        self.expect("MarketData", "telemetry-send 901", "TELEMETRY_ACCEPTED 1")
        self.expect("MarketData", "telemetry-send 902", "TELEMETRY_FULL")
        self.telemetry_pressure("telemetry-full-before-orders", returned=0)

    def capacity_alert(self):
        output = self.inspect("strategy-capacity", "--producer-status", "Strategy")
        self.inspect("strategy-scan-too-small", "--producer-status", "Strategy", "--max-records", 1,
                     error="CapacityExceeded")
        bounded = self.inspect("strategy-scan-override", "--producer-status", "Strategy", "--max-records", 4)
        check(bounded == output, "The explicit producer scan budget returned different status")
        capacity, = rows(output, "PRODUCER_STATUS")
        used = int(capacity["used_records"])
        reserved = int(capacity["reserved_records"])
        remaining = int(capacity["remaining_records"])
        check((used, reserved, remaining) == (3, 4, 1),
              f"Expected the Strategy alert one record before exhaustion: {capacity!r}")
        check(0 < int(capacity["used_bytes"]) < int(capacity["reserved_bytes"]),
              f"Strategy record alert lacks a positive remaining byte budget: {capacity!r}")
        print(f"CAPACITY ALERT Strategy committed_records={used} reserved_records={reserved} remaining_records={remaining}")

    def return_telemetry_slot(self):
        self.expect("Audit", "telemetry-receive", "TELEMETRY 1 901 1001")
        # Receiving borrows the payload. The next receive returns its slot
        # even when that next receive finds the feed empty.
        self.telemetry_pressure("telemetry-borrowed", returned=0)
        self.expect("Audit", "telemetry-receive", "TELEMETRY_EMPTY")
        self.telemetry_pressure("telemetry-returned", returned=1)

    def check_live_owners(self):
        output = self.inspect("session-live", "--session")
        definitions = {task["name"]: task for task in rows(output, "TASK")}
        for name, expected in {"MarketTelemetry": "none", "Audit": "id_only", "Strategy": "bounded"}.items():
            definition = definitions[name]
            check(definition["producer_log"] == expected, f"{name} has the wrong recording profile: {definition!r}")
            if expected != "bounded":
                check(definition["producer_log_bytes"] == definition["producer_log_publications"] == "n/a",
                      f"{name} advertised a recording budget: {definition!r}")
        tasks = {name: definition["id"] for name, definition in definitions.items()}
        owners = {owner["task_id"]: owner for owner in rows(output, "OWNERSHIP")}
        expected = {role: self.peers[role].process.pid for role in ROLES}
        expected["MarketTelemetry"] = expected["MarketData"]
        check(len(set(expected.values())) == len(ROLES),
              f"Expected five independent application processes: {expected!r}")
        for task, process_id in expected.items():
            owner = owners[tasks[task]]
            check(owner["attached"] == "yes" and int(owner["process_id"]) == process_id,
                  f"{task} has the wrong live owner: {owner!r}")
        session, = rows(output, "SESSION")
        return session["id"], tasks["Strategy"]

    def shutdown(self):
        # Audit is drained and has no outstanding processing acknowledgment.
        # Cancel its pending recorded receive before closing its endpoints.
        self.expect("Audit", "begin-wait", "WAITING")
        self.expect("Audit", "shutdown", "SHUTDOWN Audit CANCELLED")
        self.peers["Audit"].wait(0)
        self.start("Audit", 3)
        self.expect("Audit", "begin-wait", "WAITING")
        # WAITING follows an observed in-flight receive. Leave it idle past
        # its ten-second deadline before asking the replacement to close.
        time.sleep(10.5)
        self.expect("Audit", "shutdown", "SHUTDOWN Audit TIMED_OUT")
        self.peers["Audit"].wait(0)
        for role in ROLES[:-1]:
            self.expect(role, "shutdown", f"SHUTDOWN {role}")
            self.peers[role].wait(0)
        output = self.inspect("session-stopped", "--session")
        owners = rows(output, "OWNERSHIP")
        check(len(owners) == len(ROLES) + 2 and all(owner["attached"] == "no" for owner in owners),
              f"Task ownership remained after graceful shutdown: {owners!r}")
        self.inspect("telemetry-retired", "--queue-pressure", "TelemetryFeed", error="NotActive")
        print("Verified graceful shutdown of five roles, including cancelled and timed-out Audit receives.")

    def replay_orders(self, events, session_id, strategy_id):
        orders = [event for event in events if event.queue == "AuditOrders"]
        check([event.sequence for event in orders] == [1, 2, 3], "Expected three accepted Audit order sequences")
        output = self.inspect("recorded-order-replay", "--replay", "AuditOrders", 1, 3)
        summary, *records = re.split(r"(?m)(?=^producer=)", output)
        queue_id = self.queues["AuditOrders"]
        check(summary.startswith(f"session={session_id} queue={queue_id} first_sequence=1 last_sequence=3 ") and
              len(records) == len(orders), f"Unexpected replay range: {output!r}")
        for event, record in zip(orders, records):
            header, message, *fields = record.splitlines()
            identity = f"producer={strategy_id} incarnation={event.publication.incarnation}"
            check(header.startswith(f"{identity} publication={event.publication.sequence} schema=1.1 bytes=24 ") and
                  (str(queue_id), str(event.sequence)) in re.findall(r"queue=(\d+) sequence=(\d+)", header),
                  f"Replay did not preserve the accepted order's identity and route: {header!r}")
            check(message.startswith(f'message "TradingEvent" session={session_id} type=1 version=1 '
                                     f"{identity} sequence={event.publication.sequence} ") and
                  fields == ['  [0] "Kind" uint64 = 2',
                             f'  [1] "BusinessId" uint64 = {event.order}',
                             f'  [2] "Value" uint64 = {event.value}'],
                  f"Replay did not preserve the accepted order's payload: {record!r}")
        self.inspect("limited-recorded-pressure", "--queue-pressure", "AuditOrders", "--max-records", 1,
                     error="CapacityExceeded")
        self.inspect("limited-recorded-replay", "--replay", "AuditOrders", 1, 1, "--max-records", 1,
                     error="CapacityExceeded")
        bounded = self.inspect("recorded-replay-override", "--replay", "AuditOrders", 1, 1,
                               "--max-records", 4, "--max-scan-bytes", 1048576)
        check(len(re.findall(r"^producer=", bounded, re.MULTILINE)) == 1,
              "The replay override did not produce the requested record")
        self.inspect("ephemeral-replay", "--replay", "TelemetryFeed", 1, 1, error="HistoryUnavailable")
        print("Verified replay of 3 accepted orders with original publication identities and no ephemeral history.")


def run(executable, inspector, template, workspace):
    configuration = workspace / "settings.toml"
    configure(template, configuration, "all_destinations", "recover_from_log", "strict")
    with ExitStack() as cleanup:
        simulation = ReleaseSimulation(executable, inspector, configuration, workspace, cleanup)
        simulation.initialize()
        audit_events = simulation.orders("all_destinations", before_first_order=simulation.fill_telemetry)
        simulation.telemetry_pressure("telemetry-full-after-orders", returned=0)
        print("Verified recorded orders completed while the ephemeral feed stayed full.")
        simulation.capacity_alert()
        session_id, strategy_id = simulation.check_live_owners()
        simulation.return_telemetry_slot()
        simulation.fill_quote_log("recover_from_log")
        simulation.shutdown()
        audited = simulation.finish(audit_events)
        simulation.replay_orders(audit_events, session_id, strategy_id)
    print(f"Verified {PRODUCER_RECORDS} quotes, 3 orders, 2 executions, and {audited} unique audit effects.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("executable", type=Path, help="built angaria_primer_22_trading binary")
    parser.add_argument("inspector", type=Path, help="built angaria_inspect executable")
    parser.add_argument("settings", type=Path, help="trading-release.toml template")
    parser.add_argument("--workspace", type=Path, help="fresh directory for retained settings, trace, and logs")
    options = parser.parse_args()
    try:
        executable = options.executable.resolve(strict=True)
        inspector = options.inspector.resolve(strict=True)
        template = options.settings.resolve(strict=True)
        if options.workspace is not None:
            options.workspace.mkdir(parents=True)
            run(executable, inspector, template, options.workspace.resolve())
        else:
            with tempfile.TemporaryDirectory(prefix="angaria-trading-release-") as temporary:
                run(executable, inspector, template, Path(temporary))
    except (OSError, RuntimeError, KeyError, ValueError, subprocess.TimeoutExpired) as error:
        parser.exit(1, f"{error}\n")


if __name__ == "__main__":
    main()
