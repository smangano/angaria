# Source unchanged-cut evidence

The maintainer archive is `2026-12-08-source-empty-cut-9f3e8f0`. Its [catalog](archive-catalog.json) records the size and SHA-256 of each host bundle. The bundles contain the original per-message samples, worker protocol and process logs, stdout and stderr, host-load snapshots, frozen executables, build and test logs, and provenance. Linux ARM64's first timing pass remains in its `stock-duplicate/` directory. The two binaries in that pass were identical, and its trials have their own derived JSON files.

Run from the repository root with Python 3.12 or later, NumPy, and Matplotlib. The figures in this report were rendered with NumPy 1.26.4 and Matplotlib 3.10.6.

```sh
study="$PWD/benchmarks/results/source-empty-cut"
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set the directory for archive 2026-12-08-source-empty-cut-9f3e8f0}"
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
python3 -B "$study/replay.py" "$(mktemp -d)"
```

Replay authenticates the bundle and individual file checksums, checks each executable against its timing manifest and each actor transcript against its trial request, then reconstructs verified completed-message counts, per-input latency, and consumer CPU time from the original samples and worker output. It compares the regenerated JSON and charts with their committed copies.

To repeat the experiment, build the `angaria_source_selection_comparison` worker at `9f3e8f0` in Release mode with `ANGARIA_BUILD_IPC_COMPARISON=ON`, diagnostics disabled, and `-Wall -Wextra -Werror`. Freeze that executable as `source-stock`. Apply [candidate.patch](candidate.patch) to the same source and rebuild the worker with the same settings. Confirm the executable hashes differ and save the second as `source-candidate`. Put both in an empty evidence directory and pass its absolute path to [run-mac.sh](run-mac.sh), or to [run-neo.sh](run-neo.sh) as `ROOT/raw` with the checkout at `ROOT/source`. The Linux runner pins the consumer to CPU 3 and each distinct producer to its own CPU in 2, 4–10. Verify that those CPU assignments fit the target host before running.

The macOS ARM64 single-input follow-up uses [collect-single.py](collect-single.py) with the same executables. Run `--cohort formal` with both executables and `--cohort control` with stock in both positions.

## Linux x86-64

The hosted qualification used [run 48029622008](https://github.com/smangano/angaria/actions/runs/48029622008) at `43237ba6d576fb9770c5ffc46a3cbd284d82d77a`. Its workflow definition is archived alongside the executable checksums, per-trial raw samples, affinity and topology, actor stdout and stderr, build flags, and strict diagnostic output. [Hosted results](X86.md)

```sh
study="$PWD/benchmarks/results/source-empty-cut"
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set the directory for archive 2026-12-08-source-empty-cut-x86-9f3e8f0}"
python3 -B "$study/archive-x86.py" verify "$archive" "$study/x86-archive-catalog.json"
python3 -B "$study/archive-x86.py" restore "$archive" "$study/x86-archive-catalog.json"
python3 -B "$study/replay-x86.py" "$(mktemp -d)"
```

Replay needs the benchmark baseline Git object and the checked-out candidate source. It checks the source identities of both builds, the Release build flags, exact worker hashes, successful strict tests, every original trial and payload digest, and the regenerated results and graphs. To collect a fresh pair of hosted runs, use the [workflow snapshot](x86-workflow.yml) and [runner script](run-x86.sh) at the benchmark workflow commit.
