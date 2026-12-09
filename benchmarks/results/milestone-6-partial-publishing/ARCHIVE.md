# Restore Step 6.4 benchmark evidence

Archive **`2026-12-01-step-6-4-31b77ae`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records each payload's path, size and SHA-256 hash. It also records the hashes of the archive index and checksum file.

An independent archive readback verified the size and SHA-256 of all **1,897 files**, totaling **2,281,449,022 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-partial-publishing` and catalog `benchmarks/results/milestone-6-partial-publishing/archive-catalog.json`. The raw inputs restore under `benchmarks/results/milestone-6-partial-publishing/raw/`.

Reconstruct the three measured cohorts on each host from the retained output, XML, samples and sidecars.

```sh
evidence=benchmarks/results/milestone-6-partial-publishing/raw
for host in mac Linux ARM64; do
  for cohort in all-destination partial confirmation; do
    python3 -B benchmarks/publishing_study.py verify "$evidence/$host/$cohort"
  done
  python3 -B "$evidence/$host/direct/qualify_m63_direct.py" verify "$evidence/$host/direct"
done
python3 -B benchmarks/publishing_study.py verify "$evidence/neo/common-worker"

python3 -B "$evidence/tools/render_m64.py" \
  --neo-partial "$evidence/neo/partial/summary.json" --mac-partial "$evidence/mac/partial/summary.json" \
  --neo-controls "$evidence/neo/all-destination/summary.json" --mac-controls "$evidence/mac/all-destination/summary.json" \
  --tables /tmp/angaria-partial-tables.md --plot /tmp/angaria-partial-publishing.png
```

The archive also includes the source bundle based on `ff95254`, the strict test XML, the original smoke failure at the benchmark drain barrier, and the successful retest. The fixed-worker control retains its compile and link commands, worker source patch and proof that the runtime archive stayed byte-identical. Figure regeneration uses Python with Matplotlib. [Qualification report](REPORT.md)
