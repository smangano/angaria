# Restore the Step 9.2 scalar evidence

The two archives hold the original codec and IPC attempts from macOS ARM64 and Linux ARM64, strict-suite logs and JUnit files, host activity samples, and source and build provenance. The first archive contains the initial implementation, the dispatch-only experiment, and development macOS ARM64 failures corrected before qualification. The companion archive contains the final stack staging measurements and links to the earlier source through the Git bundle. [Initial and dispatch catalog](archive-catalog.json) · [Final candidate catalog](final-archive-catalog.json) · [Benchmark report](REPORT.md)

| Archive | SHA-256 verified payloads | Bytes |
| --- | ---: | ---: |
| `2026-12-06-m9-2-scalar-formats-d8aa46e` | 1,267 | 442,479,441 |
| `2026-12-06-m9-2-scalar-formats-9301d40` | 622 | 70,354,249 |

Independent archive readbacks verified all **1,889** payloads and the four archive index files. Replay from restored originals reproduced all 12 codec and IPC summaries byte for byte.

Set `ANGARIA_SCALAR_ARCHIVE_ROOT` to the common parent directory of the two archives. Run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-9-scalar-formats"
archive_root="${ANGARIA_SCALAR_ARCHIVE_ROOT:?Set the root for both Step 9.2 archive directories}"
for name in archive-catalog final-archive-catalog; do
  catalog="$study/$name.json"
  id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
  python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
  python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
done
```

Verification reads every payload and both index files. Restoration hashes the originals before writing them under the ignored `raw/` tree and preserves any identical restored copy. Recreate the published summaries from the originals with the [replay procedure](REPORT.md#replay-the-measurements).
