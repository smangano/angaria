# Configuration tool evidence

The maintainer archive `2026-12-07-step-10-3-4852d95` preserves 62 SHA-256-verified payloads. It includes both hosts’ timing samples, output and error files, build and package provenance, CPU snapshots and test logs. It retains the initial failed primer and Linux ARM64 fixture attempts. [Checksum catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory, then run these commands from the repository root.

```sh
study=benchmarks/results/milestone-10-configuration-tools
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh"
```

Replay checks the command order and sample hashes and reconstructs both summaries. To collect new data, build the `angaria_config` target and run `bash "$study/run.sh" PYTHON BUILD_DIRECTORY NEW_OUTPUT_DIRECTORY` with a Python environment that has the pinned YAML dependency.
