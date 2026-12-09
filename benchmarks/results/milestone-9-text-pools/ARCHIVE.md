# Restore the Step 9.4 text pool evidence

The full benchmark cohorts preserve macOS ARM64 and Linux ARM64 provenance, strict test logs and JUnit results, host activity snapshots, and original codec, pool and IPC timing data. The initial archive retains the first macOS ARM64 codec comparison, the failed pool setup attempts with stderr, the macOS ARM64 launcher and development diagnostics, and the initial Linux ARM64 EventFd failure with its reruns. The final archive also retains the two isolated Linux ARM64 validator experiments, including each compiler input, binary, command, and measured attempt. [Final SHA-256 catalog](archive-catalog.json) · [Writer follow-up SHA-256 catalog](writer-archive-catalog.json) · [Validator follow-up SHA-256 catalog](validator-archive-catalog.json) · [Initial SHA-256 catalog](initial-archive-catalog.json) · [Benchmark report](REPORT.md)

| Archive | SHA-256 verified payloads | Bytes |
| --- | ---: | ---: |
| `2026-12-06-m9-4-text-pools-77c1c79` | 364 | 311,271,412 |
| `2026-12-06-m9-4-text-pools-bbd4c61` | 744 | 370,184,860 |
| `2026-12-06-m9-4-text-pools-1badcdc` | 740 | 370,050,381 |
| `2026-12-06-m9-4-text-pools-057ff23` | 813 | 374,614,426 |

Independent archive readbacks verified all **2,661** payloads and the eight archive index files.

Set `ANGARIA_TEXT_POOL_ARCHIVE_ROOT` to the common Angaria benchmark archive root. Run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-9-text-pools"
archive_root="${ANGARIA_TEXT_POOL_ARCHIVE_ROOT:?Set the Angaria benchmark archive root}"
catalog="$study/archive-catalog.json"
id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
python3 -B "$study/archive.py" restore "$archive_root/$id" "$catalog"
```

Restore the earlier archives in separate checkouts so each cohort retains its original relative evidence paths.

```sh
mkdir -p "$PWD/build"
earlier=$(mktemp -d "$PWD/build/m9-text-pool-earlier.XXXXXX")
for cohort in initial writer validator; do
  catalog="$study/$cohort-archive-catalog.json"
  id=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["archive_id"])' "$catalog")
  python3 -B "$study/archive.py" verify "$archive_root/$id" "$catalog"
  mkdir "$earlier/$cohort"
  tar -xzf "$archive_root/$id/reproduction/candidate-source.tar.gz" -C "$earlier/$cohort"
  original="$earlier/$cohort/source/benchmarks/results/milestone-9-text-pools"
  python3 -B "$original/archive.py" restore "$archive_root/$id" "$catalog"
done
```

Verification independently reads the payloads and both index files. Restoration checks each file before placing it in the ignored `raw/` tree. Use the [replay procedure](REPORT.md#replay-the-measurements) to derive every published summary from the restored evidence.
