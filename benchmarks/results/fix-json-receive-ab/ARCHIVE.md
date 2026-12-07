# Direct receive A/B evidence

The [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/47792506344) executed the paired benchmark and its focused Linux correctness suite. The maintainer archive is `2026-12-07-fix-json-receive-ab-fd01a1c`. SHA-256 readback verified all 612 archive payloads. Replay reconstructed all 480 Linux timing attempts and regenerated both figures. The archive holds the original attempt archives, both toolchain and binary identities, host and affinity logs, and stdout and stderr. It also retains the native Mac strict suite and local smoke output. [Checksum catalog](archive-catalog.json) · [Report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory and run these commands from the repository root.

```sh
study=benchmarks/results/fix-json-receive-ab
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

Each reconstruction verifies the original worker commands, FIX or JSON fixture bytes, CPU placement, verified deliveries and acknowledgments, and the raw SHA-256 hashes. Replay compares both reconstructed summaries and regenerates both figures.
