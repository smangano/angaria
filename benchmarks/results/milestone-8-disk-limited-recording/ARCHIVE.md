# Restore the Step 8.4 benchmark evidence

The maintainer archive **`2026-12-05-m8-4-disk-limited-recording-f4bca53`** holds the exact source snapshot, original attempts and sidecars, macOS ARM64 and Linux ARM64 build and test logs, filesystem exhaustion evidence, and the collector's stdout and stderr. Independent archive readback verified **241 payloads** totaling **278,224,501 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the corresponding archive directory. Use collection `milestone-8-disk-limited-recording` and catalog `benchmarks/results/milestone-8-disk-limited-recording/archive-catalog.json` with the [common restoration procedure](../README.md#restore-archived-evidence).

## Replay the original attempts and regenerate the figures

The archived helper verifies the attempt hashes and reconstructs the timings and storage observations from the raw producer and consumer records. Each host has 12 smoke, 48 formal, and four long attempts. Both plots require Matplotlib and replay their raw inputs before rendering.

```sh
study="$PWD/benchmarks/results/milestone-8-disk-limited-recording"
raw="$study/raw"
replay="$raw/reproduction/replay"
capture="$PWD/benchmarks/run_with_log.sh"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/disk-recording-replay.XXXXXX")"
for host in mac Linux ARM64; do
  for cohort in smoke comparison long; do
    bash "$capture" "$logs/$host-$cohort.verify.log" \
      python3 -B "$replay/producer_log_disk_limited_study.py" verify "$raw/$host/$cohort" || exit
  done
  case "$host" in
    mac) page_bytes=16384 ;;
    Linux ARM64) page_bytes=4096 ;;
  esac
  PYTHONPATH="$replay" bash "$capture" "$logs/$host-rotation.log" \
    python3 -B "$raw/reproduction/analyze-rotation-cost.py" "$raw/$host/comparison" --page-bytes "$page_bytes" || exit
done
PYTHONPATH="$replay" bash "$capture" "$logs/figures.log" \
  python3 -B "$raw/reproduction/plot_disk_limited.py" --comparison "$raw/mac/comparison" "$raw/neo/comparison" \
  --long "$raw/mac/long" "$raw/neo/long" --output "$logs"
```

Use the log launcher for new collections and retain each new log alongside the raw attempts. The log captures setup failures even when collection stops before writing a manifest. [Collection example](../README.md#retention-for-new-studies)
