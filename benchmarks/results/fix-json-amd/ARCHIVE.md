# AMD receive study evidence

The maintainer archive `2026-12-07-fix-json-amd-5b8955e` contains 1,689 SHA-256-verified payloads. It preserves the original worker samples, build provenance, exact linked binaries, assembly, PMU probe output, initial failed Linux attempt, and native Mac checks. The [checksum catalog](archive-catalog.json) records all paths, sizes, and hashes. [Report](REPORT.md) · [Qualification run](https://github.com/smangano/angaria/actions/runs/47799171728) · [First run](https://github.com/smangano/angaria/actions/runs/47798965323)

From the repository root, point `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory.

```sh
study=benchmarks/results/fix-json-amd
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

Replay reconstructs 864 Linux attempts and 48 Mac smoke attempts from the original samples and checks all three Linux timing summaries. It verifies that the assembled and measured workers have the same SHA-256 hashes, reconstructs the static assembly metrics from the saved disassembly, and regenerates the tables and three SVG figures.
