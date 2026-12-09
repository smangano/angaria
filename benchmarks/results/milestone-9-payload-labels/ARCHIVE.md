# Restore the Step 9.1 payload label evidence

The archive holds both hosts' original mixed-length timing attempts, test logs, candidate source, build provenance, and preflight snapshots. The matching Milestone 8 control is pinned in the timing manifest and available in the [integration evidence](../milestone-8-integration/ARCHIVE.md). Use the [catalog](archive-catalog.json) to locate the archive directory.

Archive `2026-12-06-m9-1-payload-labels-21b6d5f` contains **1,240** payloads totaling **279,272,135 bytes**. An independent readback verified every payload and both index files. The archive includes the first macOS ARM64 build that exposed test-helper signature errors and the successful rerun.

Run from the repository root with Python 3.10 or later. Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory named by the catalog's `archive_id`.

```sh
study="$PWD/benchmarks/results/milestone-9-payload-labels"
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set the Step 9.1 archive directory}"
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
```

Restoration verifies every payload before placing it under the ignored `raw/` tree. Recreate the two host summaries from the originals using the [report's replay procedure](REPORT.md#replay-the-evidence).
