#!/usr/bin/env python3
"""Exercise raw verification failures using copies of one real paced Required attempt."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import tempfile

import overhead as study


def change_word(directory, role, index, column, value):
    with (directory / (role + ".bin")).open("r+b") as stream:
        stream.seek(16 + study.loss.ROW.size * index + column * 8)
        stream.write(struct.pack("<Q", value))


def run(root):
    manifest = study.read(root / "manifest.json")
    trial = next(t for t in study.plan(manifest["settings"]) if t["profile"] == "recover-required"
                 and t["payload_work"] == "precomputed" and t["interval_ns"] > 0)
    original = study.attempt_dir(root, trial)
    study.analyze(original, manifest, trial)
    accepted = study.loss.raw_rows(original / "producer.bin")
    received = study.loss.raw_rows(original / "consumer.bin")
    warmup = manifest["settings"]["warmup"]
    done = study.read(original / "done.json")
    t0 = done["producer"]["t0_ns"]
    interval = trial["interval_ns"]

    def both(directory, index, column, value):
        for role in ("producer", "consumer"):
            change_word(directory, role, index, column, value)

    def early_offer(directory):
        for i in range(warmup+1, len(accepted)):
            early = t0 + (i-warmup)*interval - 1
            if accepted[i-1][5] <= early <= accepted[i][4]:
                both(directory, i, 4, early)
                return
        # Under overload every measured offer can already be late. Replay the
        # same actor evidence with a consistently forged, slower requested
        # schedule, leaving all original packet times and digests intact.
        slower = max(r[4] - t0 for r in accepted[warmup:]) + 1
        trial["interval_ns"] = slower
        for path in [*directory.glob("*.command.json"), directory / "control.jsonl",
                     directory / "consumer.stdout.txt", directory / "producer.stdout.txt"]:
            def rewrite(item):
                argv = item if isinstance(item, list) else item.get("argv", [])
                if "--interval-ns" in argv:
                    argv[argv.index("--interval-ns")+1] = str(slower)
                if isinstance(item, dict):
                    event = item.get("value", item)
                    if isinstance(event, dict) and "interval_ns" in event:
                        event["interval_ns"] = slower
                return item
            if path.name.endswith(".command.json"):
                study.loss.write_json(path, rewrite(study.read(path)))
            else:
                lines = [json.dumps(rewrite(json.loads(line))) for line in path.read_text().splitlines()]
                path.write_text("\n".join(lines) + "\n")


    def impossible_credit(directory):
        # Defer every measured observation to the consumer's end, while
        # retaining strictly valid individual rows, clocks, ACKs, and identities.
        for i in range(warmup, len(received)):
            for column in (5, 6):
                change_word(directory, "consumer", i, column, done["consumer"]["end_ns"])

    cases = (
        ("coordinated wrong body hashes", "payload hash", lambda d: both(d, warmup, 9, accepted[warmup][9] ^ 1)),
        ("coordinated wrong publication", "publication identity", lambda d: both(d, warmup, 7, 0)),
        ("missing queue sequence", "delivery", lambda d: change_word(d, "consumer", warmup, 2, 0)),
        ("missing required ACK", "acknowledgment", lambda d: change_word(d, "consumer", warmup, 6, 0)),
        ("early scheduled offer", "absolute offer", early_offer),
        ("impossible credit window", "transport credit", impossible_credit),
        ("invalid binary sidecar header", "header", lambda d: (d / "producer.bin").write_bytes(b"INVALID!" + (d / "producer.bin").read_bytes()[8:])),
        ("unexpected actor stderr", "emitted stderr", lambda d: (d / "consumer.stderr.txt").write_text("unexpected\n")),
    )
    for label, fragment, corrupt in cases:
        with tempfile.TemporaryDirectory() as temporary:
            directory = Path(temporary) / "attempt"
            trial["interval_ns"] = interval
            shutil.copytree(original, directory)
            corrupt(directory)
            try:
                study.analyze(directory, manifest, trial)
            except (ValueError, KeyError) as exc:
                if fragment.lower() not in str(exc).lower():
                    raise AssertionError(f"{label} failed at unrelated check: {exc}") from exc
                print("Rejected", label)
            else:
                raise AssertionError(f"Verifier accepted {label}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("cohort", type=Path)
    run(parser.parse_args().cohort)
