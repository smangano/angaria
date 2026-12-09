# Restore the Step 9.5 Field constraint evidence

The archives hold exact source and dependency snapshots, build settings, strict test and primer results, thermal and background activity samples, and original codec timing files from macOS ARM64 and Linux ARM64. The initial archive includes the second macOS ARM64 cohort, the first native runs that observed the stale Session-format fixture, and development stderr. The final archive includes the isolated Linux ARM64 encoder experiment. [Final checksum catalog](archive-catalog.json) · [Initial checksum catalog](initial-archive-catalog.json) · [Benchmark report](REPORT.md)

| Archive | SHA-256 verified payloads | Bytes |
| --- | ---: | ---: |
| `2026-12-06-m9-5-field-constraints-52cb9c9` | 1,340 | 609,178,461 |
| `2026-12-06-m9-5-field-constraints-74e1c84` | 928 | 307,433,539 |

Independent archive readbacks verified all **2,268** payloads and the four archive index files.

With Python 3.10 or later, set `ANGARIA_FIELD_ARCHIVE_ROOT` to the Angaria benchmark archive root and run these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-field-constraints"
archive_root="${ANGARIA_FIELD_ARCHIVE_ROOT:?Set the Angaria benchmark archive root}"
catalog="$study/archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
```

Restore the earlier measurements into a separate checkout with the same resolved evidence paths.

```sh
catalog="$study/initial-archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
mkdir -p "$PWD/build"
initial=$(mktemp -d "$PWD/build/m9-field-constraints-initial.XXXXXX")
tar -xzf "$archive_root/$id/reproduction/candidate-source.tar.gz" -C "$initial"
initial_study="$initial/source/benchmarks/results/milestone-9-field-constraints"
python3 -B "$initial_study/archive.py" restore "$archive_root/$id" "$catalog"
```

Verification independently reads all payloads and the archive indexes. Restoration verifies each original before placing it in the ignored `raw/` tree. Use the [replay commands](REPORT.md#replay-the-measurements) to reconstruct the published summaries.
