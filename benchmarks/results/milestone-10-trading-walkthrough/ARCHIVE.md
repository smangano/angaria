# Five-process release walkthrough evidence

The maintainer archive `2026-12-07-step-10-4-cda6a16` preserves 2,016 SHA-256-verified payloads. It includes the macOS ARM64 and Linux ARM64 originals for all 84 timing attempts, including warmups, per-process stdout, stderr and traces, independent verification output, build and test records, and host activity snapshots. [Checksum catalog](archive-catalog.json) · [Timing report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching directory and run these commands from the repository root.

```sh
study=benchmarks/results/milestone-10-trading-walkthrough
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh"
```

The verifier reads the archived attempts and audit traces, checks each workload’s effects and the release scenario’s pressure, shutdown and replay results, then regenerates both tracked timing summaries. To collect fresh results, build the example and operator tool in the same strict Release build and run `bash "$study/run.sh" PYTHON BUILD_DIRECTORY NEW_OUTPUT_DIRECTORY`. The fresh results directory must not already exist.
