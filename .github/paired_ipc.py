"""Compare two builds using Angaria's checked IPC cohort runner."""
import argparse
import csv
import hashlib
import json
from pathlib import Path
import platform
import statistics
import sys

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("baseline", type=Path)
parser.add_argument("candidate", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--blocks", type=int, default=12)
args = parser.parse_args()
if args.blocks < 2:
    parser.error("Use at least two blocks to alternate the order")
source = args.source.resolve()
sys.path.insert(0, str(source / "benchmarks"))
import run_ipc_comparison as ipc

profile = "recorded-acknowledged-connection"
paths = {name: getattr(args, name).resolve(strict=True) for name in ("baseline", "candidate")}
original_argv = sys.argv[:]
sys.argv = [
    original_argv[0], str(paths["baseline"]), "--output", str(args.output),
    "--angaria-profile", profile, "--messages", "128", "--histories", "0,128",
    "--payload-bytes", "256", "--ring-slots", "8", "--blocks", str(args.blocks),
]
options, _, cases = ipc.parse_arguments()
output = args.output.resolve()
output.mkdir()
provenance = {
    "platform": platform.platform(),
    "argv": original_argv,
    "runner_sha256": hashlib.sha256((source / "benchmarks/run_ipc_comparison.py").read_bytes()).hexdigest(),
    "executable_sha256": {name: hashlib.sha256(binary.read_bytes()).hexdigest() for name, binary in paths.items()},
    "cases": cases,
}
(output / "manifest.json").write_text(json.dumps(provenance, indent=2) + "\n")
version = (source / "VERSION").read_text().strip()
records = []
with (output / "reports.jsonl").open("w", buffering=1) as stream:
    for block in range(1, args.blocks + 1):
        order = ("baseline", "candidate", "candidate", "baseline")
        if block % 2 == 0:
            order = ("candidate", "baseline", "baseline", "candidate")
        for case in cases if block % 2 else reversed(cases):
            for position, variant in enumerate(order, 1):
                directory = output / f"block-{block:02d}-h{case['history']}-{position}-{variant}"
                directory.mkdir()
                result = ipc.attempt(paths[variant], profile, case, directory, options, version)
                result.update(variant=variant, block=block, position=position)
                stream.write(json.dumps(result) + "\n")
                if result["status"] != "complete" or result["acknowledged"] != case["messages"]:
                    raise RuntimeError(f"{directory}: {result['status']}: {result['failure']}")
                records.append(result)
        print(f"Completed paired block {block}/{args.blocks}", flush=True)

with (output / "summary.csv").open("w", newline="") as stream:
    writer = csv.writer(stream)
    writer.writerow(["history", "metric", "baseline", "candidate", "percent_change",
                     "median_paired_block_percent_change", "min_paired_block_percent_change",
                     "max_paired_block_percent_change"])
    for case in cases:
        history = case["history"]
        for metric in ("logical_start_to_delivery_ns", "scheduled_to_delivery_ns", "successful_receive_api_ns",
                       "successful_send_api_ns", "bounded_cohort_verified_per_second"):
            all_values = {variant: [] for variant in paths}
            ratios = []
            for block in range(1, args.blocks + 1):
                values = {variant: [] for variant in paths}
                for record in records:
                    if record["history"] != history or record["block"] != block:
                        continue
                    if metric in record["rates"]:
                        value = record["rates"][metric]
                    else:
                        value = statistics.median_low(record["metrics"][metric])
                    values[record["variant"]].append(value)
                for variant in paths:
                    all_values[variant].extend(values[variant])
                ratios.append(100 * (statistics.median(values["candidate"]) / statistics.median(values["baseline"]) - 1))
            baseline, candidate = (statistics.median(all_values[variant]) for variant in paths)
            writer.writerow([history, metric, baseline, candidate, 100 * (candidate / baseline - 1),
                             statistics.median(ratios), min(ratios), max(ratios)])
