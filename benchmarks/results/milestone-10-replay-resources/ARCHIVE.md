# Targeted replay and resource query evidence

The maintainer archive `2026-12-07-step-10-2-2cc7ce8` preserves 42 SHA-256-verified files. It includes both hosts’ original timing samples, output and error sidecars, build provenance, host snapshots, test records and initial producer-status test failure. [Checksum catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory, then run these commands from the repository root.

```sh
study=benchmarks/results/milestone-10-replay-resources
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh"
```

Replay verifies the sample order and SHA-256 hashes and reproduces the macOS ARM64 and Linux ARM64 summaries. To collect fresh data, build the `angaria_operator_replay_cost` target and run `bash "$study/run.sh" BUILD_DIRECTORY NEW_OUTPUT_DIRECTORY`.
