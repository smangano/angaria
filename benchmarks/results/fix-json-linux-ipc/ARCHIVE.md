# FIX and JSON IPC evidence

The [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/47742431488) ran the full matrix on two standard Ubuntu 24.04 x86-64 runners. Each runner verified its original worker samples and archived the raw attempts, build settings, CPU topology and affinity, and stdout and stderr. The native Mac smoke and its sandbox-failed launch are retained separately as setup evidence.

The maintainer archive is `2026-12-06-fix-json-linux-x86-64-086940a`. SHA-256 readback verified all 370 payloads. The [checksum catalog](archive-catalog.json) records each payload's archive path, byte count, and SHA-256. [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the archive directory and run from the checkout root.

```sh
study=benchmarks/results/fix-json-linux-ipc
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

The verifier reconstructs each result from the producer and consumer samples and independently derives the expected FIFO payload hashes. Replay compares the reconstructed summaries with the originals and the published copies. It also regenerates and compares both figures.
