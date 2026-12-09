# Restore Step 6.5 benchmark evidence

Archive **`2026-12-01-step-6-5-27fdb9f`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records every file's archive path, byte count and SHA-256. It records the hashes of the archive index and checksum file as well.

An independent archive readback verified all **2,736 files**, totaling **1,115,582,419 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-publishing-retry` and catalog `benchmarks/results/milestone-6-publishing-retry/archive-catalog.json`. The raw inputs restore under `benchmarks/results/milestone-6-publishing-retry/raw/`.

Run these commands to reconstruct the collected cohorts from the raw attempts after restoration.

```sh
raw=benchmarks/results/milestone-6-publishing-retry/raw
for host in mac Linux ARM64; do
  for cohort in smoke focused focused-confirmation; do
    python3 -B benchmarks/publishing_retry_study.py verify "$raw/$host/benchmarks/$cohort"
  done
done
python3 -B benchmarks/publishing_study.py verify "$raw/mac/benchmarks/fanout-permitted"
python3 -B benchmarks/publishing_study.py verify "$raw/neo/benchmarks/fanout"
python3 -B benchmarks/publishing_study.py verify "$raw/neo/benchmarks/fanout-confirmation"
```

The initial macOS ARM64 fan-out run is retained at `raw/mac/benchmarks/fanout` with its socket error. The `strict/` directories contain the test XML and build logs, including Linux ARM64's original strict GCC build output. The Git bundle under `raw/repository/` adds the measured source and strict test fix to base `67870d2`.

After reconstructing the raw summaries, regenerate the 256-byte figure with Matplotlib.

```sh
python3 -B "$raw/tools/render.py" \
  --neo "$raw/neo/benchmarks/focused/summary.json" \
  --mac "$raw/mac/benchmarks/focused/summary.json" \
  --output /tmp/angaria-retry-comparison.png
```
