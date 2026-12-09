# Restore Step 6.3 benchmark evidence

Archive **`2026-12-01-step-6-3-ff95254`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records the path, size and SHA-256 of each archived payload, plus the hashes of the archive index and checksum file.

An independent archive readback verified the size and SHA-256 of all **1,238 payloads** totaling **2,514,028,740 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-public-publishing` and catalog `benchmarks/results/milestone-6-public-publishing/archive-catalog.json`. The files restore under `benchmarks/results/milestone-6-public-publishing/raw/`. To independently confirm the archived copy, run `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux from the archive root.

Reconstruct the two matched campaigns and the direct controls from the retained stdout, XML, timing and payload sidecars:

```sh
evidence=benchmarks/results/milestone-6-public-publishing/raw
for host in mac Linux ARM64; do
  python3 -B benchmarks/publishing_study.py verify "$evidence/$host/fanout"
  python3 -B "$evidence/$host/direct/qualify_m63_direct.py" verify "$evidence/$host/direct"
done
python3 -B "$evidence/tools/plot_publishing_study.py" \
  --mac "$evidence/mac/fanout/summary.json" --neo "$evidence/neo/fanout/summary.json" \
  --output /tmp/angaria-publishing-fanout.png --tables /tmp/angaria-publishing-fanout-tables.md
```

The archive also includes the source bundle for the measured revision, JUnit XML from the strict native suites, and the raw evidence from the build and smoke preflights. The bundle requires the previously merged `c9d607f` history. Figure regeneration uses Python with Matplotlib. [Qualification report](REPORT.md)
