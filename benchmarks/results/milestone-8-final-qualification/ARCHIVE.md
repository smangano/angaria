# Restore the final Milestone 8 qualification evidence

The maintainer archive preserves both hosts’ raw attempts, build and test results, launch logs with stdout and stderr, and the sources and scripts used to collect and replay the measurements. The catalog identifies the archive and records the expected byte count and SHA-256 of each payload, plus the digests of the archive index and checksum ledger. [Archive catalog](archive-catalog.json) · [Qualification report](REPORT.md)

The primary archive is `2026-12-06-m8-6-final-qualification-9b4f790`. An independent readback verified all 304 payloads, totaling 418,529,039 bytes, and both index files. Replaying directly from the archive produced the same summary as replaying from the hosts’ collected originals.

The follow-up archive is `2026-12-06-m8-6-neo-tail-qualification-9b4f790`. An independent readback verified all 210 payloads, totaling 281,777,795 bytes, and both index files. It preserves the 64-credit regression repeat, the fixed-rate runs, and the pinned Milestone 7 source. Its recovery scripts, source snapshot and transport logs restore under `raw/neo-followup-reproduction/`. Restore both catalogs in the same checkout to reproduce the comparative tail analysis. [Linux ARM64 follow-up catalog](neo-followup-archive-catalog.json)

## Verify and restore

Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory named by `archive_id` in the catalog. Run these commands from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-8-final-qualification"
catalog="$study/archive-catalog.json"
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set ANGARIA_BENCHMARK_ARCHIVE to the archive directory}"
mkdir -p "$PWD/build"
logs="$(mktemp -d "$PWD/build/m8-archive-restore.XXXXXX")"

bash benchmarks/run_with_log.sh "$logs/verify.log" \
  python3 -B "$study/archive.py" verify "$archive" "$catalog" &&
bash benchmarks/run_with_log.sh "$logs/restore.log" \
  python3 -B "$study/archive.py" restore "$archive" "$catalog"
```

Verification rereads the archive index, all checksums and every payload from storage. Restoration copies only catalog entries into the ignored `raw/` tree. It verifies each copy before placing it at the restore path and requires any existing copy to match. Then use the restored raw samples with the replay procedure in the qualification report to reconstruct the benchmark results and figures. [Replay procedure](REPORT.md) · [Archive policy](../README.md#restore-archived-evidence)

## Seal a new collection

Wait for both hosts to finish writing to the evidence directory before sealing it. Keep collection and replay logs, including failed attempts, inside the evidence directory. Set the source to that closed local directory, the archive to a fresh archive directory, and the catalog to a fresh local path outside the source. Keep the seal and readback logs beside the local catalog.

```sh
bash benchmarks/run_with_log.sh "$logs/seal.log" \
  python3 -B "$study/archive.py" seal "$source" "$archive" "$catalog" &&
bash benchmarks/run_with_log.sh "$logs/readback.log" \
  python3 -B "$study/archive.py" verify "$archive" "$catalog"
```

Publish the catalog and report after the independent readback passes. Retain the original evidence if a copy is interrupted. A subsequent seal requires a fresh destination and local catalog path.

## Transfer the Linux ARM64 evidence

On Linux ARM64, use `run-neo.sh WORK PHASE` from the pinned source tree. After every phase and verification log has closed, use `pack-neo.sh WORK`. It writes `neo-evidence.tar` and `NEO-TRANSFER.SHA256` beside `WORK/evidence`. Transfer those two files to a fresh local receipt directory. On macOS ARM64, `receive-neo.sh RECEIPT_DIR EVIDENCE_DIR` verifies the tar and each payload before publishing to the requested new Linux ARM64 evidence directory. It retains the original transfer and file checksum ledgers under `setup/neo-transfer/`.

If an earlier launch failed before it could write to `WORK/evidence`, copy the stopped evidence tree and those earlier logs to a fresh directory on Linux ARM64. Pack the copy using the same pinned script. This keeps the original evidence and failed launch logs in place.
