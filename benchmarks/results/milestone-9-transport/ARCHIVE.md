# Restore and verify the transport study

The study keeps benchmark summaries, the exact archive catalog, and the historical plot in Git. The corresponding maintainer archive is `2026-12-06-m9-transport-5651682`. It retains original paired attempts, queue-credit trials, decoded perf samples and original perf data, compiler settings, background snapshots, and logs with stdout and stderr. The archive contains 2,066 SHA-256-verified payloads. The study verified 564 timing attempts and eight completed profiler attempts. Rejected source variants and failed launches are preserved.

From the checkout root, point `ANGARIA_BENCHMARK_ARCHIVE` at that archive, then restore and replay.

```sh
study=benchmarks/results/milestone-9-transport
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

The replay reconstructs the timing metrics from raw attempts before comparing the summaries and figures. It also checks the producer and consumer cycle estimates against the decoded profiler samples and the recorded measurement windows. The raw profiler data and decoded text are verified against the archive's SHA-256 catalog. The profiled processes ran on Linux ARM64. A fresh symbolization also needs the original executables, build IDs, operating-system libraries, and addresses from the native host. The archived decoded samples retain the symbol strings available at collection time.
