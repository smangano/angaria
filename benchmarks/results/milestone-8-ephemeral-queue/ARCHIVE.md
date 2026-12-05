# Restore the Step 8.2 benchmark evidence

The maintainer archive **`2026-12-05-m8-2-ephemeral-7849a85`** contains the original Mac Studio and Neo attempts, raw sidecars, native build and test logs, preflight and postflight samples, and the exact source snapshot. Independent NAS readback verified **236 payloads** totaling **170,276,573 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. Use collection `milestone-8-ephemeral-queue` and catalog `benchmarks/results/milestone-8-ephemeral-queue/archive-catalog.json` with the [common restoration procedure](../README.md#restore-archived-evidence).

Run the archived replay helper against the restored attempt files. It checks attempt hashes and reconstructs measurements from the producer and consumer sidecars, command transcripts, and process events. Matplotlib is required for the chart.

```sh
study="$PWD/benchmarks/results/milestone-8-ephemeral-queue"
raw="$study/raw"
replay="$raw/reproduction/replay"
for host in mac neo; do
  for cohort in smoke comparison wide-paced; do
    python3 -B "$replay/ephemeral_queue_study.py" verify "$raw/$host/$cohort" || exit
  done
done
PYTHONPATH="$replay" python3 -B "$study/plot_ephemeral.py" \
  "$raw/mac/comparison" "$raw/neo/comparison" --output /tmp/angaria-ephemeral-comparison.png
PYTHONPATH="$replay" python3 -B "$study/inspect_backlog.py" \
  "$raw/mac" "$raw/neo" --output /tmp/angaria-ephemeral-backlog.json
```
