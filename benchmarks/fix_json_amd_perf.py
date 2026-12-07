"""Collect optional AMD perf counters in fresh IPC attempts after timing."""

import csv
import os
from pathlib import Path
import re
import select
import shutil
import subprocess
import tempfile
import time

import fix_json_amd as study
import fix_json_ipc as fix
import loss_study as loss


FORMAT = "angaria-fix-json-amd-perf-v1"
PERF_DRIVER = Path(__file__).resolve()
clock_ns = loss.ipc.clock_ns


def counter_rows(path):
    if not path.is_file():
        return []
    observations = []
    with path.open() as stream:
        for row in csv.reader(stream):
            if len(row) < 5 or row[0].lstrip().startswith("#"):
                continue
            count, _, event, runtime, percent = (field.strip() for field in row[:5])
            if re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", count) and runtime.isdigit():
                coverage = percent.rstrip("%")
                if re.fullmatch(r"[0-9]+(?:\.[0-9]+)?", coverage):
                    observations.append(dict(event=event, count=float(count), running_ns=int(runtime),
                                             running_percent=float(coverage)))
    return observations


class Counter:
    """Start disabled and use perf control acknowledgments to bound the window."""

    def __init__(self, executable, events, sudo, role, pid, control_dir, output):
        self.name = f"perf-{role}-{'sudo' if sudo else 'user'}"
        self.output = output
        self.role = role
        self.process = None
        self.descriptors = []
        self.buffer = b""
        self.metadata = dict(role=role, pid=pid, events=events, sudo=sudo, control_ns={})
        self.stat = output / (self.name + ".csv")
        ctl, ack = (control_dir / (self.name + suffix) for suffix in (".ctl", ".ack"))
        command = (["sudo", "-n", "--"] if sudo else []) + [
            str(executable), "stat", "--no-big-num", "-x", ",", "-o", str(self.stat),
            "--delay=-1", "--control", f"fifo:{ctl},{ack}", "-p", str(pid),
        ]
        for event in events:
            command.extend(("-e", event))
        self.metadata["argv"] = command
        try:
            for fifo in (ctl, ack):
                os.mkfifo(fifo, 0o600)
                self.descriptors.append(os.open(fifo, os.O_RDWR | os.O_NONBLOCK))
            with (output / (self.name + ".stdout.txt")).open("wb") as stdout, \
                    (output / (self.name + ".stderr.txt")).open("wb") as stderr:
                self.process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stdout, stderr=stderr)
            self.send("disable", "ready")
            self.acknowledge("ready")
        except (OSError, ValueError) as error:
            self.metadata.setdefault("error", str(error))

    def send(self, command, key):
        if "error" in self.metadata:
            return
        try:
            loss.require(self.process is not None and self.process.poll() is None, "perf exited before control")
            self.metadata["control_ns"][key + "_sent"] = clock_ns()
            os.write(self.descriptors[0], (command + "\n").encode("ascii"))
        except (OSError, ValueError) as error:
            self.metadata.setdefault("error", str(error))

    def acknowledge(self, key):
        if "error" in self.metadata:
            return
        try:
            deadline = time.monotonic() + 1
            while b"\n" not in self.buffer:
                loss.require(self.process.poll() is None, "perf exited before acknowledging control")
                remaining = deadline - time.monotonic()
                loss.require(remaining > 0, "perf control acknowledgment timed out")
                if select.select([self.descriptors[1]], [], [], min(remaining, .05))[0]:
                    self.buffer += os.read(self.descriptors[1], 4096)
            line, self.buffer = self.buffer.split(b"\n", 1)
            loss.require(line.strip() == b"ack", f"Unexpected perf control acknowledgment: {line!r}")
            self.metadata["control_ns"][key + "_acknowledged"] = clock_ns()
        except (OSError, ValueError) as error:
            self.metadata.setdefault("error", str(error))

    def finish(self, done):
        if self.process is not None:
            try:
                if self.process.poll() is None:
                    # The target workers have exited by now. Some perf versions
                    # also accept an explicit stop with counters disabled.
                    if self.descriptors:
                        os.write(self.descriptors[0], b"stop\n")
                self.metadata["returncode"] = self.process.wait(timeout=2)
            except (OSError, subprocess.TimeoutExpired) as error:
                self.metadata.setdefault("error", str(error))
                try:
                    self.process.terminate()
                    self.metadata["returncode"] = self.process.wait(timeout=1)
                except (OSError, subprocess.TimeoutExpired) as termination:
                    self.metadata["termination_error"] = str(termination)
        for descriptor in self.descriptors:
            os.close(descriptor)
        self.metadata["observations"] = counter_rows(self.stat)
        self.metadata["worker_window_ns"] = done
        times = self.metadata["control_ns"]
        boundaries = ("enable_sent", "enable_acknowledged", "disable_sent", "disable_acknowledged")
        if done and all(name in times for name in boundaries):
            self.metadata["covers_worker_window"] = (
                times["enable_acknowledged"] <= done["active_start_ns"] <= done["end_ns"] <= times["disable_sent"])
            self.metadata["leading_ns_upper_bound"] = done["active_start_ns"] - times["enable_sent"]
            self.metadata["trailing_ns_upper_bound"] = times["disable_acknowledged"] - done["end_ns"]
        else:
            self.metadata["covers_worker_window"] = False
        return self.metadata


def profiled_workers(executable, groups):
    class ProfiledWorkers(loss.source.Workers):
        def __init__(self, directory, timeout):
            super().__init__(directory, timeout)
            self.control_dir = tempfile.TemporaryDirectory(prefix="fix-amd-perf-control-")
            self.counters = []
            self.done = {}

        def events(self, expected):
            result = super().events(expected)
            if set(expected.values()) == {"WARM"}:
                for role, event in result.items():
                    for sudo, names in groups.items():
                        self.counters.append(Counter(executable, names, sudo, role, event["pid"],
                                                     Path(self.control_dir.name), self.directory))
            if set(expected.values()) == {"DONE"}:
                self.done = {role: {key: event[key] for key in ("active_start_ns", "end_ns")}
                             for role, event in result.items()}
                self._control_counters("disable")
            return result

        def send(self, names, message):
            super().send(names, message)
            if message.startswith("START ") and any("error" not in c.metadata for c in self.counters):
                target = int(message.split()[1]) - 1_000_000
                time.sleep(max(0.0, (target - clock_ns() - 250_000) / 1e9))
                while clock_ns() < target:
                    pass
                self._control_counters("enable")

        def _control_counters(self, command):
            for counter in self.counters:
                counter.send(command, command)
            for counter in self.counters:
                counter.acknowledge(command)

        def close(self):
            try:
                super().close()
            finally:
                try:
                    results = [counter.finish(self.done.get(counter.role)) for counter in self.counters]
                    loss.write_json(self.directory / "counter-windows.json", results)
                finally:
                    self.control_dir.cleanup()

    return ProfiledWorkers


def profile_attempts(smoke):
    # The timing matrix already compares FIX and JSON. The diagnostic checks
    # the two FIX sizes and two credit caps once per revision and ACK mode.
    attempts = []
    for request in study.plan(False):
        if request["round"] == 1 and request["format"] == "fix":
            case = dict(request["workload"], messages=1024 if smoke else 32768)
            attempts.append(dict(request, attempt=len(attempts) + 1, workload=case))
    return attempts


def profile(options):
    capability = loss.load_json(options.perf_config.read_text())
    host = fix.host_identity()
    output = options.output.resolve()
    eligible = host["arch"] == "x86_64" and host["vendor"] == "AuthenticAMD"
    if not eligible or not capability.get("available") or not capability.get("events"):
        output.mkdir(parents=True)
        loss.write_json(output / "capabilities.json", capability)
        loss.write_json(output / "status.json", dict(status="unavailable", host=host))
        print("AMD PMU diagnostics unavailable on this worker", flush=True)
        return

    executable = Path(options.perf_executable).resolve(strict=True)
    loss.require(executable.is_file() and executable == Path(capability["executable"]).resolve(strict=True),
                 "Use the same perf executable that passed capability probes")
    groups = {}
    for spec in capability["events"]:
        name, sudo = spec["name"], spec["sudo"]
        loss.require(type(sudo) is bool and isinstance(name, str) and re.fullmatch(r"[a-zA-Z0-9][a-zA-Z0-9_:.=/\-]*", name),
                     f"Invalid qualified perf event: {spec!r}")
        groups.setdefault(sudo, []).append(name)

    attempts = profile_attempts(options.smoke)
    output, roots, commits, binaries, files, manifest = study.prepare(options, attempts, FORMAT)
    loss.write_json(output / "capabilities.json", capability)
    shutil.copyfile(PERF_DRIVER, output / PERF_DRIVER.name)
    manifest["perf_driver_sha256"] = loss.sha256(PERF_DRIVER)
    original = loss.source.Workers
    loss.source.Workers = profiled_workers(executable, groups)
    try:
        for request in attempts:
            study.ab.collect_attempt(binaries[request["revision"]], request, output, manifest)
    finally:
        loss.source.Workers = original
    study.complete(output, roots, commits, files, manifest)
    loss.write_json(output / "status.json", dict(status="collected", attempts=len(attempts), host=host))
