# Restore the Step 9.7 qualification evidence

The archive contains the measured candidate and both baseline source snapshots, compiler settings, strict tests, host activity samples, and original timing and verification artifacts from macOS ARM64 and Linux ARM64. [Checksum catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Archive `2026-12-06-m9-7-final-qualification-137dba6` holds **2,090** payloads totaling **623,838,664 bytes**, along with both checksum indexes.

With Python 3.10 or later, set `ANGARIA_M9_ARCHIVE_ROOT` to the Angaria benchmark archive root and run these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-final-qualification"
root="${ANGARIA_M9_ARCHIVE_ROOT:?Set the Angaria benchmark archive root}"
catalog="$study/archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$root/$id" "$catalog"
python3 -B "$study/archive.py" restore "$root/$id" "$catalog"
```

The verifier reads every payload, the archive index, and its checksums. Restoration writes the original files to the ignored `raw/` directory. The [replay commands](REPORT.md#replay-the-measurements) use the recorded source revision and original samples to reconstruct the published summaries.
