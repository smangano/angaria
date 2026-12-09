# Restore Milestone 6 integration evidence

Archive **`2026-12-02-milestone-6-integration-055c4ea`** is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records each payload's path, byte count and SHA-256, plus the archive index and checksum file hashes.

An independent archive readback verified all **1,272 payloads**, totaling **1,724,860,260 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory for this archive ID. Use the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-6-integration` and catalog `benchmarks/results/milestone-6-integration/archive-catalog.json`. It restores to `benchmarks/results/milestone-6-integration/raw/`. From the benchmark archive root, `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux checks payloads in place.

Run these commands from a checkout that has the restored files. Set `source` to the path to the measured `055c4ea7602281168ba25919fc3afa70729aff90` checkout. The archived incremental Git bundle under `repository/` requires base `921fb99c4f2192f2bf70c302b1e980d36820f0c9` and provides the measured source commit. The results are independent of the absolute paths used during the original collection.

```sh
raw="$PWD/benchmarks/results/milestone-6-integration/raw"
source=/path/to/055c4ea-checkout
for host in mac Linux ARM64; do
  native="$raw/$host/native-benchmarks"
  confirm="$raw/$host/fanout-confirmation"
  case "$host" in mac) label="macOS ARM64" ;; Linux ARM64) label="Linux ARM64" ;; esac
  for case in small-fanout wide-fanout; do
    python3 -B "$source/benchmarks/publishing_study.py" verify "$native/$case" || exit
  done
  python3 -B "$source/benchmarks/publishing_study.py" verify "$confirm/confirm-d2-fanout" || exit
  python3 -B "$native/setup/ordinary_m68.py" --head-root "$source" verify "$native/direct" || exit
  python3 -B "$native/setup/report_summary.py" "$native" "$label" > "/tmp/angaria-m68-$host-summary.json" || exit
  python3 -B "$confirm/setup/report_summary.py" "$confirm" "$label" \
    > "/tmp/angaria-m68-$host-confirmation.json" || exit
done
python3 -B benchmarks/results/milestone-6-integration/plot_integration.py \
  --mac /tmp/angaria-m68-mac-summary.json \
  --neo /tmp/angaria-m68-neo-summary.json --output /tmp/angaria-m68-paired-performance.png
```

The plotter needs Matplotlib. Each `strict/` tree contains build and test logs, JUnit and the trading simulation records. Each `native-benchmarks/setup/` contains commands, object hashes, the source comparison and study scripts. The [0.6.7 archive guide](../milestone-6-final-qualification/ARCHIVE.md) covers the earlier full Milestone 6 study.
