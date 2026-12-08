# Source unchanged-cut evidence

The maintainer archive is `/Volumes/Angaria/benchmarks/2026-12-08-source-empty-cut-9f3e8f0`. Its [catalog](archive-catalog.json) records the size and SHA-256 of each host bundle. The bundles contain the original per-message samples, worker protocol and process logs, stdout and stderr, host-load snapshots, frozen executables, build and test logs, and provenance. Neo's first timing pass remains in its `stock-duplicate/` directory. The two binaries in that pass were identical, and its trials have their own derived JSON files.

Run from the repository root with Python 3.12 or later, NumPy, and Matplotlib. The figures in this report were rendered with NumPy 1.26.4 and Matplotlib 3.10.6.

```sh
study="$PWD/benchmarks/results/source-empty-cut"
archive="/Volumes/Angaria/benchmarks/2026-12-08-source-empty-cut-9f3e8f0"
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
python3 -B "$study/replay.py" "$(mktemp -d)"
```

Replay authenticates the bundle and individual file checksums, checks each executable against its timing manifest and each actor transcript against its trial request, then reconstructs verified completed-message counts, per-input latency, and consumer CPU time from the original samples and worker output. It compares the regenerated JSON and charts with their committed copies.

To repeat the experiment, build the `angaria_source_selection_comparison` worker at `9f3e8f0` in Release mode with `ANGARIA_BUILD_IPC_COMPARISON=ON`, diagnostics disabled, and `-Wall -Wextra -Werror`. Freeze that executable as `source-stock`. Apply [candidate.patch](candidate.patch) to the same source and rebuild the worker with the same settings. Confirm the executable hashes differ and save the second as `source-candidate`. Put both in an empty evidence directory and pass its absolute path to [run-mac.sh](run-mac.sh), or to [run-neo.sh](run-neo.sh) as `ROOT/raw` with the checkout at `ROOT/source`. The Linux runner pins the consumer to CPU 3 and each distinct producer to its own CPU in 2, 4–10. Verify that those CPU assignments fit the target host before running.

The Mac single-input follow-up uses [collect-single.py](collect-single.py) with the same executables. Run `--cohort formal` with both executables and `--cohort control` with stock in both positions.
