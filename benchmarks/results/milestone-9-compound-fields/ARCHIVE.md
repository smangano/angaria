# Restore the Step 9.3 compound Field evidence

The archives hold the original codec and IPC attempts from macOS ARM64 and Linux ARM64, strict CTest logs and JUnit results, background activity snapshots, and source and build provenance. The first archive retains the development macOS ARM64 test run that observed a diagnostic mismatch while compiling the evolving code. The second archive retains the single-pass staging experiment and its original failed launch, which stopped before timing because of an incorrect branch name. Each formal cohort uses a clean source pin rebuilt on both hosts. The first evidence transfer also retains an incorrect verification-log path and the successful retry. [Initial catalog](archive-catalog.json) · [Follow-up catalog](followup-archive-catalog.json) · [Benchmark report](REPORT.md)

| Archive | SHA-256 verified payloads | Bytes |
| --- | ---: | ---: |
| `2026-12-06-m9-3-compound-fields-cbf8146` | 638 | 370,668,600 |
| `2026-12-06-m9-3-compound-fields-4c37cc3` | 624 | 70,652,181 |

Independent archive readbacks verified all **1,262** payloads and the four archive index files. Replay from the restored originals reproduced the eight codec and IPC summaries and the Linux ARM64 tail analysis byte for byte.

Set `ANGARIA_COMPOUND_ARCHIVE_ROOT` to the common parent directory of the two archives. Run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-9-compound-fields"
archive_root="${ANGARIA_COMPOUND_ARCHIVE_ROOT:?Set the root for both Step 9.3 archives}"
for name in archive-catalog followup-archive-catalog; do
  catalog="$study/$name.json"
  id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
  python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
  python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
done
```

Verification independently reads every payload and both index files. Restoration verifies each original before placing it under the ignored `raw/` tree. Regenerate the published summaries using the [replay procedure](REPORT.md#replay-the-measurements).
