"""Check matched run rosters, raw protocol transcripts, packet digests and outcomes."""

import argparse
from pathlib import Path
from unittest.mock import patch

import numpy as np

import collect
from collect import source
from run_ipc_comparison import pinned_dependency


def packet_digests(rows):
    # FNV-1a over the existing 64-byte benchmark packet, across independent rows.
    keys = [(row[0], row[1], row[2], 64) for row in rows]
    header = np.array([(source.PACKET_MAGIC, *key[:3], 1) for key in keys], dtype="<u8").view("u1")
    digests = np.full(len(keys), 14695981039346656037, dtype=np.uint64)
    prime = np.uint64(1099511628211)
    for column in header.T:
        np.bitwise_xor(digests, column, out=digests)
        digests *= prime
    initial = np.array([key[0] * 17 + key[1] * 31 for key in keys], dtype=np.uint64)
    for offset in range(40, 64):
        np.bitwise_xor(digests, (initial + offset) & 255, out=digests)
        digests *= prime
    result = dict(zip(keys, map(int, digests)))
    for index in (0, len(keys) // 2, len(keys) - 1):
        source.require(
            result[keys[index]] == source.packet_hash(*keys[index]), "Independent payload check failed"
        )
    return result


def measure(attempt, row, manifest):
    source.require(
        source.load_json((attempt / "request.json").read_text()) == row, "Attempt request differs"
    )
    case = collect.case(row, manifest["cohort"])
    producers = case["inputs"] if case["layout"] == "distinct" else 1
    rows = [
        entry
        for i in range(producers)
        for entry in source.read_samples(attempt / f"producer-{i}.samples.bin")
    ]
    hashes = packet_digests(rows)
    with patch.object(source, "packet_hash", lambda *key: hashes[key]):
        trial = source.validate_attempt(
            attempt,
            row,
            case,
            manifest["version"],
            pinned_dependency(),
            collect.cpus(row, manifest["pin"]),
            manifest["binaries"][row["arm"]],
        )
    consumer = trial["local_window_resources"]["consumer"]
    per_input = trial["per_input"]
    metrics = dict(
        completed_per_second=trial["completed_per_second"],
        delivered=trial["delivered"],
        acknowledgments=trial["acknowledgments"],
        consumer_cpu_ns_per_message=(consumer["user_ns"] + consumer["system_ns"]) / trial["delivered"],
        worst_delivery_p99_ns=max(r["delivery"]["p99_ns"] for r in per_input),
        primary_delivery_p99_ns=per_input[0]["delivery"]["p99_ns"],
    )
    if row["profile"] == "rr-required":
        metrics["worst_ack_p99_ns"] = max(r["acknowledgment"]["p99_ns"] for r in per_input)
    return dict(row, metrics=metrics, per_input=per_input)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("cohort", type=Path)
    ap.add_argument("host", choices=("mac", "neo"))
    ap.add_argument("output", type=Path)
    args = ap.parse_args()
    m = source.load_json((args.cohort / "manifest.json").read_text())
    expected = collect.plan(m["cohort"])
    source.require(
        m["version"] == "0.10.8" and m["pin"] == (args.host == "neo"), "Wrong version or CPU placement"
    )
    source.require(
        m["attempts"] == expected and len(list(args.cohort.glob("attempt-*"))) == len(expected),
        "Incomplete or changed trial roster",
    )
    source.require(
        (m["hashes"]["stock"] == m["hashes"]["candidate"]) == (m["cohort"] == "control"),
        "Wrong stock/candidate identity",
    )
    rows = [measure(args.cohort / f"attempt-{r['attempt']:03d}", r, m) for r in expected]
    source.write_json(args.output, dict(host=args.host, cohort=m["cohort"], hashes=m["hashes"], rows=rows))
    print(
        f"{args.host} {m['cohort']}: validated {len(rows)} trials and "
        f"{sum(row['metrics']['delivered'] for row in rows):,} measured messages",
        flush=True,
    )


if __name__ == "__main__":
    main()
