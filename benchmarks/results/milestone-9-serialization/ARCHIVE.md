# Restore the Step 9.6 serialization evidence

Both archives hold exact source and dependency snapshots, compiler settings, strict test and primer results, host activity samples, and original codec timing files from macOS ARM64 and Linux ARM64. The initial archive includes the development attempts. The final archive also retains the hosted macOS compiler log that identified the deployment-target issue. [Final checksum catalog](archive-catalog.json) · [Initial checksum catalog](initial-archive-catalog.json) · [Benchmark report](REPORT.md)

| Archive | SHA-256 verified payloads | Bytes |
| --- | ---: | ---: |
| `2026-12-06-m9-6-serialization-b68aaac` | 1,012 | 305,459,837 |
| `2026-12-06-m9-6-serialization-b9e64e8` | 1,022 | 305,380,017 |

With Python 3.10 or later, set `ANGARIA_SERIALIZATION_ARCHIVE_ROOT` to the Angaria benchmark archive root and run these commands from the repository root.

```sh
study="$PWD/benchmarks/results/milestone-9-serialization"
archive_root="${ANGARIA_SERIALIZATION_ARCHIVE_ROOT:?Set the Angaria benchmark archive root}"
catalog="$study/archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
```

Restore the initial evidence into a separate checkout to keep both runs available.

```sh
catalog="$study/initial-archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
mkdir -p "$PWD/build"
initial=$(mktemp -d "$PWD/build/m9-serialization-initial.XXXXXX")
tar -xzf "$archive_root/$id/reproduction/candidate-source.tar.gz" -C "$initial"
initial_study="$initial/source/benchmarks/results/milestone-9-serialization"
python3 -B "$initial_study/archive.py" restore "$archive_root/$id" "$catalog"
```

Verification reads every payload and both archive indexes. Restoration checks the original files before placing them in each checkout's ignored `raw/` directory. Use the [replay commands](REPORT.md#replay-the-measurements) to reconstruct the final timing summaries.
