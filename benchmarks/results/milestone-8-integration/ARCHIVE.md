# Restore the Milestone 8 integration evidence

The integration archive holds the fresh **0.8.7** runs from macOS ARM64 and Linux ARM64. The measured source is `506fe3f92ae038325bfb50965675838c4a4e0e49` and the matched **0.8.6** staging control is `91b0faeb72273b68cb71e946b501fd08a9ea61bb`. The archive preserves the two hosts’ strict tests and isolated disk-full results, raw direct IPC attempts, composed pressure checks, host load samples, stdout and stderr, and source and build provenance. [Archive catalog](archive-catalog.json) · [Integration report](REPORT.md)

The primary archive is `2026-12-06-m8-integration-506fe3f`. It contains 264 verified payloads totaling 244,055,131 bytes, including the macOS ARM64 confirmation. The companion archive `2026-12-06-m8-integration-neo-pressure-506fe3f` contains 42 verified payloads totaling 16,109,452 bytes and restores under `raw/neo-pressure-confirmation/`. Both readbacks verified the index files and every original payload. [Linux ARM64 pressure archive catalog](neo-pressure-archive-catalog.json)

## Verify and restore

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory identified by `archive_id` in the integration catalog. Run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-8-integration"
catalog="$study/archive-catalog.json"
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set ANGARIA_BENCHMARK_ARCHIVE to the integration archive directory}"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/m8-integration-restore.XXXXXX")"

bash benchmarks/run_with_log.sh "$logs/verify.log" \
  python3 -B "$study/archive.py" verify "$archive" "$catalog" &&
bash benchmarks/run_with_log.sh "$logs/restore.log" \
  python3 -B "$study/archive.py" restore "$archive" "$catalog"
```

Repeat the verification and restore commands with the companion archive directory and `$study/neo-pressure-archive-catalog.json`. Verification independently rereads both index files and every payload. Restoration checks each copy before placing it under the ignored `raw/` tree and preserves any existing byte-identical copy. Use the restored sources and raw samples with the replay instructions in the integration report. [Integration report](REPORT.md) · [Common archive policy](../README.md#restore-archived-evidence)

## Step 8.6 evidence

The full native qualification and Linux ARM64 latency follow-up retain their own source pins and original archive catalogs. Use the Step 8.6 archive guide to restore, verify, and replay those collections. [Step 8.6 archive guide](../milestone-8-final-qualification/ARCHIVE.md) · [Step 8.6 performance and recovery report](../milestone-8-final-qualification/REPORT.md)

## Seal fresh evidence

Use the closed local evidence directory as `evidence` and a fresh archive directory as `new_archive`. Put `new_catalog` and the seal and verification logs outside the evidence directory. Keep collection logs with the raw runs, including failed attempts.

```sh
bash benchmarks/run_with_log.sh "$logs/seal.log" \
  python3 -B "$study/archive.py" seal "$evidence" "$new_archive" "$new_catalog" &&
bash benchmarks/run_with_log.sh "$logs/readback.log" \
  python3 -B "$study/archive.py" verify "$new_archive" "$new_catalog"
```

Keep the original local attempts until a separate readback passes. A seal never replaces an existing archive or catalog.
