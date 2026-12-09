# Restore the Step 8.1 benchmark evidence

The two archives preserve the original isolation and native benchmark attempts, process preflights, strict test logs, source snapshots, and exact replay tools. A separate SHA-256 readback verifies each archive's payloads, index and checksum file. [Benchmark report](REPORT.md)

| Host | Archive ID | Verified payloads | Bytes | Catalog |
| --- | --- | ---: | ---: | --- |
| macOS ARM64 | `2026-12-05-m8-1-mac-8c2a698` | 496 | 718,389,621 | [macOS ARM64 catalog](archive-catalog.json) |
| Linux ARM64 | `2026-12-05-m8-1-neo-8c2a698` | 360 | 243,998,357 | [Linux ARM64 catalog](neo-archive-catalog.json) |

Use the [common restoration procedure](../README.md#restore-archived-evidence) twice. Set `ANGARIA_BENCHMARK_ARCHIVE` to each archive in turn. Use collection argument `milestone-8-producer-isolation` and the corresponding catalog path relative to the checkout. The macOS ARM64 archive supplies the shared `raw/runner-source` directory. The Linux ARM64 archive restores under `raw/neo`.

Replay the smoke and complete native attempts before using their results. The renderer replays both formal isolation cohorts before plotting and requires Matplotlib.

```sh
study="$PWD/benchmarks/results/milestone-8-producer-isolation"
raw="$study/raw"
for host in mac Linux ARM64; do
  python3 -B "$raw/runner-source/producer_isolation_study.py" verify "$raw/$host/isolation-smoke" || exit
  for cohort in native-smoke native-comparison; do
    python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/$host/$cohort" || exit
  done
done
python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/mac/native-confirmation" || exit
PYTHONPATH="$raw/runner-source" python3 -B "$study/plot_isolation.py" \
  "$raw/mac/isolation-comparison" "$raw/neo/isolation-comparison" \
  --output /tmp/angaria-order-path-pressure.png
```
