"""Reconstruct userspace cycles from the archived decoded Neo perf samples."""

from collections import Counter
from decimal import Decimal
import json
from pathlib import Path
import runpy
import sys


def summarize(profile_root, reader, source):
    sys.path.insert(0, str(source / "benchmarks"))
    import run_end_to_end as study

    sample = reader["SAMPLE"]
    cases, _ = study.plan(False, "public-send")
    case = dict(cases["credit-64"], messages=139264, warmup_messages=8192)
    revisions = (("base", "0.6.8"), ("head", "0.9.7"))
    rows = []
    for round_number in (1, 2):
        for label, profile in reader["PROFILES"]:
            for revision, version in revisions if round_number == 1 else reversed(revisions):
                directory = profile_root / f"{round_number}-{label}-{revision}"
                evidence = study.load_json((directory / "evidence.json").read_text())
                checked = study.validate_evidence(directory, profile, case, evidence, version)
                windows = {
                    role: [report["pid"], report["measured_window_start_ns"], report["measured_window_end_ns"]]
                    for role, report in evidence["reports"].items()
                }
                samples = Counter()
                cycles = {role: Counter() for role in windows}
                with (directory / "perf-script.log").open() as decoded:
                    for line in decoded:
                        matched = sample.match(line)
                        if matched is None:
                            continue
                        pid, timestamp, period, symbol = matched.groups()
                        nanos = int(Decimal(timestamp) * 1_000_000_000)
                        for role, (actor, start, end) in windows.items():
                            if int(pid) == actor and start <= nanos <= end:
                                samples[role] += 1
                                cycles[role][symbol] += int(period)
                rows.append(dict(round=round_number, profile=label, revision=revision, windows=windows,
                                 samples=dict(samples), cycles=cycles,
                                 completed=checked["rates"]["measured_completed_per_second"]))
    return rows


if __name__ == "__main__":
    source, profile_root, recorder, expected = map(Path, sys.argv[1:])
    actual = summarize(profile_root, runpy.run_path(str(recorder)), source)
    if actual != json.loads(expected.read_text()):
        raise SystemExit("Reconstructed Neo perf sample counts or cycles differ")
    print(f"Verified {len(actual)} Neo profiler attempts from worker evidence and decoded perf samples")
