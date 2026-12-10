# Restore the Step 8.2 benchmark evidence

The maintainer archive **`2026-12-05-m8-2-ephemeral-7849a85`** contains the original macOS ARM64 and Linux ARM64 attempts, raw sidecars, native build and test logs, preflight and postflight samples, and the exact source snapshot. Independent archive readback verified **236 payloads** totaling **170,276,573 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. Use collection `milestone-8-ephemeral-queue` and catalog `benchmarks/results/milestone-8-ephemeral-queue/archive-catalog.json` with the [common restoration procedure](../README.md#restore-archived-evidence).

## Restore recovered collector stderr

The supplemental archive **`2026-12-05-m8-2-ephemeral-stderr-7849a85`** contains three original stderr tracebacks copied from terminal command records and a provenance note. Two came from initial 1,024-byte paced launches that stopped during setup. The third came from the macOS ARM64 primary collector's summary step after all 36 attempts had been saved. archive readback verified all four payloads (4,452 bytes). The original archive and its checksums remain intact. [Supplement catalog](stderr-archive-catalog.json)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the supplemental directory. In the common restoration procedure, pass collection `milestone-8-ephemeral-queue/raw/recovered-stderr` and catalog `benchmarks/results/milestone-8-ephemeral-queue/stderr-archive-catalog.json`.

## Replay and regenerate results

Run the archived replay helper against the restored attempt files. It checks attempt hashes and reconstructs measurements from the producer and consumer sidecars, command transcripts, and process events. The launcher captures stdout and stderr in a fresh log for each command. Matplotlib is required for the chart.

```sh
study="$PWD/benchmarks/results/milestone-8-ephemeral-queue"
raw="$study/raw"
replay="$raw/reproduction/replay"
capture="$PWD/benchmarks/run_with_log.sh"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/ephemeral-replay-logs.XXXXXX")"
for host in mac Linux ARM64; do
  for cohort in smoke comparison wide-paced; do
    bash "$capture" "$logs/$host-$cohort.verify.log" \
      python3 -B "$replay/ephemeral_queue_study.py" verify "$raw/$host/$cohort" || exit
  done
done
PYTHONPATH="$replay" bash "$capture" "$logs/plot.log" \
  python3 -B "$study/plot_ephemeral.py" "$raw/mac/comparison" "$raw/neo/comparison" \
  --output "$logs/transport-comparison.png" || exit
PYTHONPATH="$replay" bash "$capture" "$logs/backlog.log" \
  python3 -B "$study/inspect_backlog.py" "$raw/mac" "$raw/neo" \
  --output "$logs/wide-backlog.json"
```

When collecting a new cohort, use the same launcher for the `collect` command. Keep this log alongside the raw attempts, including when setup fails before a manifest exists. [Capture example](../README.md#retention-for-new-studies)
