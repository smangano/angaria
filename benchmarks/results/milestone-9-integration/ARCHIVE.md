# Milestone 9 integration archive

The maintainer archive `2026-12-06-m9-integration-514b454` contains the two native test runs, fixed and mixed benchmark attempts, build identities, background activity snapshots, and stdout and stderr. SHA-256 readback verified 1,213 payloads. The replay covers 192 timing attempts across both hosts, including the macOS ARM64 repeat and the same-binary control. The [catalog](archive-catalog.json) records the archive path, byte length, and SHA-256 for each payload. [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. Run the following commands from the repository root. The restored raw directories are ignored by Git.

```sh
study=benchmarks/results/milestone-9-integration
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

The fixed verifier reconstructs completed deliveries, latency, and throughput from the retained attempt archives. The mixed verifier checks each length and payload hash, Required acknowledgments, record bytes, and measurement windows. Replay compares those results with the published summaries and regenerates the fixed-message figure.
