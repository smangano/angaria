# Restore Step 6.6 benchmark evidence

Archive **`2026-12-01-step-6-6-d312282`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records each payload's archive path, byte count and SHA-256, plus the hashes of the archive index and checksum file.

An independent archive readback verified all **2,704 files**, totaling **498,648,970 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Use the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-publishing-recovery` and catalog `benchmarks/results/milestone-6-publishing-recovery/archive-catalog.json`. The raw inputs restore under `benchmarks/results/milestone-6-publishing-recovery/raw/`.

Reconstruct the performance summaries from the original samples.

```sh
raw=benchmarks/results/milestone-6-publishing-recovery/raw
for host in mac Linux ARM64; do
  for cohort in smoke recovery; do
    python3 -B benchmarks/publishing_recovery_study.py verify "$raw/$host/recovery-study/$cohort"
  done
  python3 -B benchmarks/publishing_study.py verify "$raw/$host/fanout-study/fanout"
done
python3 -B benchmarks/publishing_recovery_study.py verify "$raw/mac/recovery-study/initial-smoke"
python3 -B benchmarks/publishing_recovery_study.py verify "$raw/neo/recovery-confirmation/recovery"
python3 -B benchmarks/publishing_study.py verify "$raw/mac/fanout-study/fanout-confirmation"
python3 -B "$raw/tools/partial-phase-slice.py" "$raw/neo/recovery-study/recovery"
```

After reconstructing the summaries, regenerate the figure with Matplotlib.

```sh
python3 -B "$raw/tools/render.py" \
  --neo "$raw/neo/recovery-study/recovery/summary.json" \
  --mac "$raw/mac/recovery-study/recovery/summary.json" \
  --output /tmp/angaria-recovery-comparison.png
```

The strict test XML and original build logs are in each host's `strict/` directory. The macOS ARM64 worker preflight transcript, Linux ARM64 fan-out smoke, and host build records are also retained. The Git bundle under `raw/repository/` adds the measured source to base `6dcffd1`.
