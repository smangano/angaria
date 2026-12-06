# Restore the Step 9.6 serialization evidence

The archive holds the exact source and dependency snapshots, compiler settings, strict test and primer results, host activity samples, and original codec timing files from Mac Studio and Neo. It includes development attempts and the stderr from each timing process. [Checksum catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Archive `2026-12-06-m9-6-serialization-b9e64e8` contains **1,022** payloads totaling **305,380,017 bytes**, plus the two archive indexes.

With Python 3.10 or later, set `ANGARIA_SERIALIZATION_ARCHIVE_ROOT` to the Angaria benchmark archive root and run these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-serialization"
archive_root="${ANGARIA_SERIALIZATION_ARCHIVE_ROOT:?Set the Angaria benchmark archive root}"
catalog="$study/archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
```

Verification reads every payload and both archive indexes. Restoration checks the original files before placing them in the ignored `raw/` directory. Use the [replay commands](REPORT.md#replay-the-measurements) to reconstruct the four published timing summaries.
