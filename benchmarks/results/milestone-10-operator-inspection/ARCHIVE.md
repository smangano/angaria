# Operator inspection evidence

The maintainer archive `2026-12-07-step-10-1-4045118` stores 81 SHA-256-verified payloads. It includes both runs from each host, raw samples, stdout and stderr, build provenance, background snapshots, native checks, and the initial setup failures. The [checksum catalog](archive-catalog.json) records each path, size, and digest. [Report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. From the repository root, verify, restore, and reconstruct the results.

```sh
study=benchmarks/results/milestone-10-operator-inspection
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh"
```

To collect fresh samples, build `angaria_operator_task_status_cost` in strict Release and run `bash "$study/run.sh" BUILD_DIRECTORY NEW_OUTPUT_DIRECTORY`. The script records both host snapshots and sidecar logs. Use `summarize.py` with that output directory to validate the paired observations and compute the quantiles.
