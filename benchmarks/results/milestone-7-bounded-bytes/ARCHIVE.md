# Restore Step 7.2 bounded-byte benchmark evidence

Archive **`2026-12-02-step-7-2-b78e277`** is in the maintainer Angaria benchmark archive. The [catalog](archive-catalog.json) records the relative paths, byte counts and SHA-256 digests of the raw payloads, plus the hashes of the archive index and checksum file.

An independent archive readback verified all **3,717 payloads**, totaling **1,919,890,452 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-7-bounded-bytes` and catalog `benchmarks/results/milestone-7-bounded-bytes/archive-catalog.json`. This restores the files to `benchmarks/results/milestone-7-bounded-bytes/raw/`. From the benchmark archive root, `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux verifies the stored payloads in place.

Reconstruct the measured runs from the retained worker logs, raw sidecars and producer headers using the exact archived runners.

```sh
raw="$PWD/benchmarks/results/milestone-7-bounded-bytes/raw"
for host in mac Linux ARM64; do
  cohort="$raw/$host/benchmarks/qualification"
  python3 -B "$cohort/runner-source/bounded_byte_study.py" verify "$cohort" || exit
done
python3 -B "$raw/tools/report_tables.py" \
  --mac "$raw/mac/benchmarks/qualification/summary.json" \
  --neo "$raw/neo/benchmarks/qualification/summary.json"
python3 -B "$raw/tools/plot_bounds.py" \
  --mac "$raw/mac/benchmarks/qualification/summary.json" \
  --neo "$raw/neo/benchmarks/qualification/summary.json" \
  --output /tmp/angaria-step-7-2-mixed-direct.png
```

The plotter needs Matplotlib. Each host's benchmark tree contains its native build provenance and any smoke attempts. The strict trees contain build logs and CTest/JUnit evidence. The bundles under `repository/` preserve the implementation, measurement and final strict-test sources as a chain beginning at staging `4c45217`. The preserved unsuccessful setup and smoke attempts show their original commands and errors.
