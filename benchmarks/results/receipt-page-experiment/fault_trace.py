"""Trace task-local major faults across the WARM/DONE measurement barriers."""

import argparse
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys

BENCH = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(BENCH))
# Load by path: profile is also the name of a Python standard-library module.
import importlib.util

spec = importlib.util.spec_from_file_location("overhead_profiles", BENCH / "results/benchmark-overhead/profile.py")
profiles = importlib.util.module_from_spec(spec)
spec.loader.exec_module(profiles)
study = profiles.study
require = study.require
ROLES = profiles.ROLES


class FaultWorkers(profiles.MeasuredWorkers):
    def events(self, expected):
        events = study.source.Workers.events(self, expected)
        phase = expected["producer"]
        if phase in ("WARM", "DONE"):
            for role in ROLES:
                pid = events[role]["pid"]
                for name in ("maps", "stat"):
                    shutil.copyfile(f"/proc/{pid}/{name}", self.directory / f"{role}.{phase}.{name}")
            if phase == "WARM":
                cmd = profiles.read(self.directory / "setup.command.json")
                session = Path(cmd[cmd.index("--directory") + 1])
                for path in session.glob("*.progress.ang"):
                    with path.open("rb") as stream:
                        (self.directory / (path.name + ".header")).write_bytes(stream.read(4096))
        if profiles.read(self.directory / "case.json")["trace"]:
            if phase == "WARM":
                for role in ROLES:
                    self.attach(role, events[role]["pid"])
            if phase == "DONE":
                self.stop_profilers()
        return events

    def attach(self, role, pid):
        read_ctl, write_ctl = os.pipe()
        read_ack, write_ack = os.pipe()
        argv = [
            "perf",
            "record",
            "--clockid",
            "mono",
            "-e",
            "major-faults:u",
            "-c",
            "1",
            "-d",
            "-m",
            "256",
            "-o",
            str(self.directory / (role + ".data")),
            "-p",
            str(pid),
            "-D",
            "-1",
            "--control",
            f"fd:{read_ctl},{write_ack}",
        ]
        profiles.save(self.directory / (role + ".perf-command.json"), argv)
        self.attached_fds.append(write_ctl)
        try:
            with (self.directory / (role + ".perf-stderr")).open("wb") as err:
                p = subprocess.Popen(argv, pass_fds=(read_ctl, write_ack), stdout=err, stderr=err)
            self.attached.append((role, p))
            os.close(write_ack)
            write_ack = None
            os.write(write_ctl, b"enable\n")
            require(
                select.select([read_ack], [], [], 10)[0] and os.read(read_ack, 64).strip(b"\0\n") == b"ack",
                "Missing perf enable acknowledgement",
            )
            self.record(dict(kind="perf-enabled", worker=role, pid=pid, observed_ns=study.ipc.clock_ns()))
        finally:
            for fd in (read_ctl, write_ack, read_ack):
                if fd is not None:
                    os.close(fd)


def collect(binary, root, pair_source=None):
    root.mkdir()
    profiles.capture(root, "elf.txt", ["readelf", "-n", str(binary)])
    profiles.capture(root, "perf-version.txt", ["perf", "version"])
    shutil.copyfile(binary, root / binary.name)
    source = pair_source / "benchmarks" if pair_source is not None else BENCH
    shutil.copyfile(source / "loss_comparison.cpp", root / "worker.cpp")
    version = "0.10.5"
    if pair_source is not None:
        for name in ("VERSION", "recorded_progress.cpp", "CMakeCache.txt"):
            shutil.copyfile(binary.parent / name, root / name)
        version = (root / "VERSION").read_text().strip()
    profiles.save(
        root / "metadata.json",
        dict(
            page_size=os.sysconf("SC_PAGE_SIZE"),
            version=version,
            pair_arm=binary.parent.name if pair_source else None,
            cpus=[2, 3],
            clock="CLOCK_MONOTONIC",
            work="precomputed",
        ),
    )
    for workload, size in (("fixed", 64), ("mixed", 1024)):
        for policy in ("recover-required", "recover-none"):
            for trace in (True, False):
                path = root / (workload + "-" + policy + ("-trace" if trace else "-control"))
                path.mkdir()
                case = dict(
                    inputs=1,
                    messages=65536,
                    warmup=512,
                    consumer_delay_ms=0,
                    ring_slots=64,
                    payload_bytes=size,
                    payload_work="precomputed",
                    budget_ms=90000,
                )
                if workload == "mixed":
                    case["payload_schedule"] = "mixed"
                profiles.save(path / "case.json", dict(case=case, policy=policy, trace=trace))
                study.execute(binary, dict(profile=policy), case, path, 120, 2, [2, 3], worker_factory=FaultWorkers)
                if trace:
                    for role in ROLES:
                        argv = [
                            "perf",
                            "script",
                            "--ns",
                            "-i",
                            str(path / (role + ".data")),
                            "-F",
                            "pid,tid,time,event,addr,ip,sym,dso",
                        ]
                        profiles.save(path / (role + ".decode-command.json"), argv)
                        profiles.capture(path, role + ".faults", argv)
                print(path.name, flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("binary", type=Path)
    p.add_argument("root", type=Path)
    p.add_argument("--pair-source", type=Path)
    opts = p.parse_args()
    collect(opts.binary.resolve(strict=True), opts.root.resolve(), opts.pair_source)
