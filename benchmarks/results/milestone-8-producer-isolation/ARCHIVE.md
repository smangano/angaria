# Restore the Step 8.1 Mac Studio evidence

Archive **`2026-12-05-m8-1-mac-8c2a698`** contains the original Mac isolation and native benchmark samples, process preflights, strict test logs, source snapshots, and the exact replay tools. Independent SHA-256 readback verified **496 payloads** totaling **718,389,621 bytes**, plus the archive index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to that directory. Restore `milestone-8-producer-isolation` with `benchmarks/results/milestone-8-producer-isolation/archive-catalog.json` using the [common restoration procedure](../README.md#restore-archived-evidence).

Replay the smoke and complete native attempts before using their results. The renderer replays the formal isolation cohort before plotting and requires Matplotlib.

```sh
study="$PWD/benchmarks/results/milestone-8-producer-isolation"
raw="$study/raw"
python3 -B "$raw/runner-source/producer_isolation_study.py" verify "$raw/mac/isolation-smoke"
for cohort in native-smoke native-comparison native-confirmation; do
  python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/mac/$cohort" || exit
done
PYTHONPATH="$raw/runner-source" python3 -B "$study/plot_isolation.py" \
  "$raw/mac/isolation-comparison" --output /tmp/angaria-order-path-pressure.png
```
