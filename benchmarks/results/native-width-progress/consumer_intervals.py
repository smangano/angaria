"""Locate elapsed consumer work in saturated Required trials after full transport verification."""

import argparse
import json
from pathlib import Path
from statistics import median

import numpy as np


def rows(path, count):
    with path.open("rb") as stream:
        if stream.read(16) != b"ANGLOSS1" + count.to_bytes(8, "little"):
            raise ValueError("Incorrect loss sidecar header")
        return np.fromfile(stream, dtype="<u8").reshape(count, 12)


def measure(root):
    manifest = json.loads((root / "manifest.json").read_text())
    messages, warmup = (manifest["settings"][key] for key in ("messages", "warmup"))
    cells = {}
    for request in json.loads((root / "summary.json").read_text()):
        t = request["request"]
        if t["interval_ns"] or t["profile"] != "recover-required":
            continue
        directory = root / ("attempt-%05d" % t["attempt"])
        sent, received = (
            rows(directory / (role + ".bin"), warmup + messages)[warmup:]
            for role in ("producer", "consumer")
        )
        if len(sent) != messages or len(received) != messages:
            raise ValueError("Attempt exposure differs")
        returned = sent[:, 5]
        observed, acknowledged = received[:, 5], received[:, 6]
        if np.any(acknowledged < observed) or np.any(observed[1:] < acknowledged[:-1]):
            raise ValueError("Incorrect consumer event order")
        # An accepted send return strictly before the previous ACK proves the next message was ready.
        ready = returned[1:] < acknowledged[:-1]
        after_observation = acknowledged - observed
        ready_turn = (observed[1:] - acknowledged[:-1])[ready]
        cell = cells.setdefault(t["cohort"] + "-" + t["case"], {})
        for key, value in (
            ("observed_to_ack_ns", after_observation),
            ("ready_next_observation_ns", ready_turn),
        ):
            m = cell.setdefault(key, {arm: [] for arm in ("baseline", "candidate")})
            m[t["arm"]].append(
                dict(
                    count=len(value),
                    mean_ns=float(value.mean()),
                    p50_ns=int(np.quantile(value, 0.50, method="inverted_cdf")),
                    p99_ns=int(np.quantile(value, 0.99, method="inverted_cdf")),
                )
            )
    for cell in cells.values():
        for m in cell.values():
            if any(len(v) != 6 for v in m.values()):
                raise ValueError("Missing paired saturated observations")
            stats = {}
            for stat in ("count", "mean_ns", "p50_ns", "p99_ns"):
                a, b = ([x[stat] for x in m[arm]] for arm in ("baseline", "candidate"))
                stats[stat] = dict(
                    baseline=median(a),
                    candidate=median(b),
                    paired_percent=median([100 * (y / x - 1) for x, y in zip(a, b)]),
                )
            m["summary"] = stats
    return cells


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("transport", type=Path)
    cli.add_argument("output", type=Path)
    args = cli.parse_args()
    args.output.write_text(
        json.dumps(measure(args.transport), indent=2, sort_keys=True) + "\n"
    )
