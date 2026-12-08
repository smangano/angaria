"""Probe first consumer launch through READY and a fresh consumer reopening the same Session."""
import argparse
import ctypes
import hashlib
import json
import mmap
import os
from pathlib import Path
import platform
import select
import struct
import subprocess
import sys
import tempfile
import time
import traceback


def save(path, data):
    path.write_text(json.dumps(data, indent=2) + "\n")


def residency(path, expected):
    """mincore queries the backing file cache before reading even its header."""
    length = path.stat().st_size
    pagesize = mmap.PAGESIZE
    count = (length + pagesize - 1) // pagesize
    libc = ctypes.CDLL(None, use_errno=True)
    libc.mmap.restype = ctypes.c_void_p
    libc.mmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_int, ctypes.c_int,
                          ctypes.c_int, ctypes.c_longlong]
    libc.mincore.argtypes = [ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
    libc.munmap.argtypes = [ctypes.c_void_p, ctypes.c_size_t]
    with path.open("rb", buffering=0) as stream:
        addr = libc.mmap(None, length, mmap.PROT_READ, mmap.MAP_SHARED, stream.fileno(), 0)
        if addr == ctypes.c_void_p(-1).value:
            raise OSError(ctypes.get_errno(), "mmap")
        try:
            vector = (ctypes.c_ubyte * count)()
            if libc.mincore(addr, length, vector):
                raise OSError(ctypes.get_errno(), "mincore")
        finally:
            libc.munmap(addr, length)
        header = stream.read(184)
    start, end = (struct.unpack_from("<Q", header, n)[0] for n in (120, 168))
    assert 0 < start <= end <= length and end - start == expected * 64
    cut = min(start + 1024 * 1024, end)
    # Count pages wholly inside each interval to exclude shared edge pages.
    def region(low, high):
        flags = vector[(low + pagesize - 1) // pagesize:high // pagesize]
        return dict(pages=len(flags), resident=sum(bit & 1 for bit in flags))
    return dict(bytes=length, inode=path.stat().st_ino, start=start, end=end,
                page_size=pagesize, flags_hex=bytes(vector).hex(),
                prefix=region(start, cut), tail=region(cut, end))


def ready_usage(pid):
    if sys.platform == "linux":
        status = Path(f"/proc/{pid}/status").read_text()
        fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
        rss = next(line.split()[1] for line in status.splitlines() if line.startswith("VmRSS:"))
        return dict(rss_bytes=int(rss) * 1024, minor=int(fields[7]), major=int(fields[9]))
    rss = subprocess.check_output(["ps", "-o", "rss=", "-p", str(pid)], text=True)
    return dict(rss_bytes=int(rss.strip()) * 1024)


def endpoint(command, session, out, phase, expected):
    with (out / (phase + ".stderr")).open("wb") as err:
        started = time.monotonic_ns()
        process = subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err)
        try:
            if not select.select([process.stdout], [], [], 60)[0]:
                raise TimeoutError("consumer READY")
            line = process.stdout.readline()
            elapsed = time.monotonic_ns() - started
            (out / (phase + ".stdout")).write_bytes(line)
            assert json.loads(line)["event"] == "READY", line
            usage = ready_usage(process.pid)
            paths = list(session.glob("*.progress.ang"))
            assert len(paths) == 1
            pages = residency(paths[0], expected)
            # Closing stdin at READY triggers the worker's ordinary exception unwinding
            # and endpoint destructors, before a WARMUP or any traffic.
            process.stdin.close()
            _, status, ru = os.wait4(process.pid, 0)
            process.returncode = os.waitstatus_to_exitcode(status)
            tail = process.stdout.read()
            with (out / (phase + ".stdout")).open("ab") as log:
                log.write(tail)
            assert process.returncode == 1 and json.loads(tail) == {
                "event": "ERROR", "message": "benchmark: Unexpected loss comparison barrier"}, tail
            return dict(argv=command, ready_ns=elapsed, ready_usage=usage, progress=pages,
                        peak_rss_bytes=int(ru.ru_maxrss) * (1 if sys.platform == "darwin" else 1024),
                        minor=ru.ru_minflt, major=ru.ru_majflt, exit=process.returncode)
        finally:
            if process.poll() is None:
                process.kill()
                process.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("pair", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--pairs", type=int, default=6)
    args = parser.parse_args()
    args.output.mkdir(parents=True, exist_ok=False)
    with (args.output / "controller-exception.log").open("x") as errors:
        try:
            collect(args)
        except BaseException:
            traceback.print_exc(file=errors)
            raise


def collect(args):
    executables = {v: (args.pair / v / "angaria_loss_comparison").resolve()
                   for v in ("baseline", "candidate")}
    save(args.output / "provenance.json", dict(host=platform.node(), platform=platform.platform(),
         python=sys.version, argv=sys.argv, binaries={v: hashlib.sha256(p.read_bytes()).hexdigest()
         for v, p in executables.items()}, script=hashlib.sha256(Path(__file__).read_bytes()).hexdigest()))
    for pair in range(args.pairs):
        for index, profile in enumerate(("recover-required", "recover-none")):
            order = list(executables)
            if (pair + index) % 2:
                order.reverse()
            for variant in order:
                out = args.output / f"{pair+1:02}-{profile}-{variant}"
                out.mkdir()
                with tempfile.TemporaryDirectory(dir=args.output) as tmp:
                    session = Path(tmp) / "session"
                    base = [str(executables[variant]), "--profile", profile, "--directory", str(session),
                            "--messages", "33000", "--warmup", "0", "--ring-slots", "64"]
                    setup = base + ["--role", "setup"]
                    proc = subprocess.run(setup, capture_output=True, timeout=60)
                    (out / "setup.stdout").write_bytes(proc.stdout)
                    (out / "setup.stderr").write_bytes(proc.stderr)
                    assert proc.returncode == 0 and json.loads(proc.stdout)["event"] == "SETUP"
                    initial = sorted(p.name for p in session.iterdir())
                    save(out / "post-setup-files.json", initial)
                    assert not list(session.glob("*.progress.ang"))
                    command = base + ["--role", "consumer", "--output", str(out / "unused.rows")]
                    expected = 33016 if profile == "recover-required" else 0
                    result = dict(pair=pair+1, order=order, variant=variant, profile=profile, setup=setup)
                    for phase in ("first", "reopen"):
                        result[phase] = endpoint(command, session, out, phase, expected)
                        save(out / "result.json", result)
                    assert result["first"]["progress"]["inode"] == result["reopen"]["progress"]["inode"]


if __name__ == "__main__":
    main()
