# Restore the Step 8.5 retention evidence

The maintainer archive **`2026-12-06-m8-5-recorded-retention-d28399f`** contains the pinned source, both hosts' original timing samples and stderr, build and strict-test logs, load samples, the isolated-volume regression, and the replay tools. Independent archive readback verified **68 payloads** totaling **86,443,098 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. Use collection `milestone-8-recorded-retention` and catalog `benchmarks/results/milestone-8-recorded-retention/archive-catalog.json` with the [common restoration procedure](../README.md#restore-archived-evidence).

## Replay and regenerate the results

The archived renderer validates the full attempt roster and every timing population. It derives storage and replay counts from the format geometry and recomputes percentiles and rates from the original samples. Matplotlib is required for the chart.

```sh
study="$PWD/benchmarks/results/milestone-8-recorded-retention"
raw="$study/raw"
capture="$PWD/benchmarks/run_with_log.sh"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/retention-replay.XXXXXX")"
bash "$capture" "$logs/replay.log" \
  python3 -B "$raw/reproduction/plot_retention.py" \
  "$raw/mac/logs/timed.log" "$raw/neo/logs/timed.log" --output "$logs"
```

Use the same log launcher when collecting new data. Keep a fresh log for every launch, including failures before any timed attempt. [Collection example](../README.md#retention-for-new-studies)
