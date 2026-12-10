# Restore the Step 8.3 benchmark evidence

The maintainer archive **`2026-12-05-m8-3-recorded-segmentation-e143985`** contains the original macOS ARM64 and Linux ARM64 attempts, raw timing and storage sidecars, stdout and stderr, native build and test logs, host load samples, and the source snapshot. Independent archive readback verified **179 payloads** totaling **150,905,203 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. Use collection `milestone-8-recorded-segmentation` and catalog `benchmarks/results/milestone-8-recorded-segmentation/archive-catalog.json` with the [common restoration procedure](../README.md#restore-archived-evidence).

## Verify attempts and regenerate the chart

The archived helper checks all nine smoke attempts and 36 formal attempts per host. It verifies the original attempt hashes, matches the producer and consumer sidecars, validates the recorded storage layout, and reconstructs the metrics. The chart regeneration also replays both formal cohorts. Matplotlib is required for chart regeneration.

```sh
study="$PWD/benchmarks/results/milestone-8-recorded-segmentation"
raw="$study/raw"
replay="$raw/reproduction/replay"
capture="$PWD/benchmarks/run_with_log.sh"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/segment-replay-logs.XXXXXX")"
for host in mac Linux ARM64; do
  for cohort in smoke comparison; do
    bash "$capture" "$logs/$host-$cohort.verify.log" \
      python3 -B "$replay/producer_log_segment_study.py" verify "$raw/$host/$cohort" || exit
  done
  PYTHONPATH="$replay" bash "$capture" "$logs/$host-rotation-analysis.log" \
    python3 -B "$raw/reproduction/compare-rotation-time.py" "$raw/$host/comparison" || exit
  PYTHONPATH="$replay" bash "$capture" "$logs/$host-rollover-delivery-tail.log" \
    python3 -B "$raw/reproduction/compare-rollover-delivery-tail.py" "$raw/$host/comparison" || exit
done
PYTHONPATH="$replay" bash "$capture" "$logs/plot.log" \
  python3 -B "$study/plot_segmentation.py" "$raw/mac/comparison" "$raw/neo/comparison" \
  --output "$logs/segmentation-comparison.png"
```

Use the log launcher for new collections and keep each log with its raw attempts. The log captures setup failures even when a collector stops before it writes a manifest. [Collection example](../README.md#retention-for-new-studies)
