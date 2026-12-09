# Restore Milestone 6 final benchmark evidence

Archive **`2026-12-02-step-6-7-2b00b0d`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records the relative path, byte count and SHA-256 of each payload, plus the hashes of the archive index and checksum file.

An independent archive readback verified all **3,930 files**, totaling **3,199,241,162 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Use the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-final-qualification` and catalog `benchmarks/results/milestone-6-final-qualification/archive-catalog.json`. The raw tree restores under `benchmarks/results/milestone-6-final-qualification/raw/`.

Reconstruct the main performance and archive capture results from the saved inputs.

```sh
raw=benchmarks/results/milestone-6-final-qualification/raw
for host in mac Linux ARM64; do
  native="$raw/$host/native-benchmarks"
  for cohort in fanout-final fanout-paired partial; do
    python3 -B benchmarks/publishing_study.py verify "$native/$cohort"
  done
  python3 -B benchmarks/publishing_recovery_study.py verify "$native/recovery"
  python3 -B "$native/setup/ordinary_m67.py" --head-root "$PWD" verify "$native/direct"
  capture="$raw/$host/archive-capture"
  python3 -B "$capture/setup/archive_capture.py" verify "$capture/smoke"
  python3 -B "$capture/setup/archive_capture.py" verify "$capture/capture"
done
python3 -B benchmarks/publishing_study.py verify "$raw/neo/native-benchmarks/fanout-singleton-confirmation"
python3 -B "$raw/tools/paused-maxima.py" \
  "$raw/neo/native-benchmarks/fanout-final" "$raw/mac/native-benchmarks/fanout-final"
```

Regenerate the figure from the reconstructed fan-out summaries with Matplotlib.

```sh
python3 -B "$raw/tools/plot-fanout.py" \
  --neo "$raw/neo/native-benchmarks/fanout-final/summary.json" \
  --mac "$raw/mac/native-benchmarks/fanout-final/summary.json" \
  --output /tmp/angaria-milestone-6-fanout.png \
  --tables /tmp/angaria-milestone-6-fanout-tables.md
```

Each host's `strict/` contains test XML and build logs. The `simulation/` directories contain the effective TOML, role transcripts, audit traces and binary provenance for all eight tested policy combinations. The release build records and object comparisons are in each host's `native-benchmarks/setup/`. The Git bundle under `raw/repository/` adds the measured source to base `ae479fb`.

The historical 0.6.3 reconstruction used the original Step 6.3 archive. Its raw files already have their own catalog. [Step 6.3 archive](../milestone-6-public-publishing/ARCHIVE.md)
