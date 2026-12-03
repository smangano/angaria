# Restore the Queue backlog study

Archive **`2026-12-03-m7-backlog-a332519`** in the maintainer benchmark archive contains the original Neo pilot and four-round sweep. A SHA-256 readback verified **209 payloads**, totaling **314,852,051 bytes**, along with the index and checksum file. The build logs, exact source overlays, original role transcripts, sample files and runner accompany the retained attempts. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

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
