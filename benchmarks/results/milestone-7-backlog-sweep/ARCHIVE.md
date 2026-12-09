# Restore the Queue backlog study

Archive **`2026-12-03-m7-backlog-a332519`** in the maintainer benchmark archive contains the original Linux ARM64 pilot and four-round sweep. A SHA-256 readback verified **209 payloads**, totaling **314,852,051 bytes**, along with the index and checksum file. The build logs, exact source overlays, original role transcripts, sample files and runner accompany the retained attempts. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. Restore collection `milestone-7-backlog-sweep` with catalog `benchmarks/results/milestone-7-backlog-sweep/archive-catalog.json` using the [common restoration procedure](../README.md#restore-archived-evidence).

From the repository root, replay the pilot and render the figures. The rendering command reconstructs the complete main cohort from the producer and receiver rows and original actor transcripts. It requires Python and Matplotlib.

```sh
study="$PWD/benchmarks/results/milestone-7-backlog-sweep"
raw="$study/raw"
python3 -B "$raw/runner-source/backlog_sweep.py" verify "$raw/neo/pilot"
PYTHONPATH="$raw/runner-source" python3 -B "$study/plot_backlog_sweep.py" \
  "$raw/neo/qualification" --output-dir /tmp/angaria-backlog-figures
python3 -B "$raw/reproduction/summarize.py" "$raw/neo/qualification" /tmp/angaria-backlog-summary.json
```

## Collect a new comparison

On Linux, build `angaria_source_selection_comparison` in Release with `ANGARIA_BUILD_IPC_COMPARISON=ON` and diagnostics and Cachegrind disabled. Build both revisions with the same comparison adapter and `ipc_comparison_support.h`. Pass their build directories and full Git commit IDs. Choose two available CPUs for the producer and consumer, in that order, and a fresh output directory.

```sh
python3 -B benchmarks/backlog_sweep.py collect \
  --baseline "$baseline_build" --baseline-commit "$baseline_commit" \
  --candidate "$candidate_build" --candidate-commit "$candidate_commit" \
  --host "$(hostname)" --cpus 2 3 --pilot --output /tmp/angaria-backlog-pilot
python3 -B benchmarks/backlog_sweep.py verify /tmp/angaria-backlog-pilot
```

Omit `--pilot` and choose a new output directory for the four-round measurement. The default credit sweep compares continuous offers with 625,000 scheduled offers per second. Use `--fixed-rate` to select another positive rate from the runner's rate sweep.
