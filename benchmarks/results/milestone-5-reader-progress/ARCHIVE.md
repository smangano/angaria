# Raw evidence and restoration

Archive ID: **`2026-11-29-7e3b8baf60dd`**. Measured implementation: **`7e3b8baf60dd2520e19bdda3e039037cefde94c1`**, framework **0.5.2**. The [restoration catalog](archive-catalog.json) identifies each omitted payload by original path, archive path, bytes and SHA-256. It also records the complete cohort inventory and archive-index checksum. The private archive location is not stored in this repository.

The archive preserves all **727 original attempts**: the separately declared 36-attempt Linux probe and 691 final qualification attempts, including 40 correctness-only ARM smokes. It includes unfavorable observations, raw archives, original build/test/reconstruction logs, helper sources and source snapshots for all three measured revisions. No attempts were discarded. Publication requires an independent size/SHA-256 reread of every copied NAS file before compact outputs and the catalog appear here.

Use the [restoration guide](../README.md#restore-archived-evidence) with this study's catalog. For example, restore only `milestone-5-reader-progress/linux-arm64-smoke/multi`, passing `benchmarks/results/milestone-5-reader-progress/archive-catalog.json` as the second argument to the guide's command. Set `ANGARIA_BENCHMARK_ARCHIVE` to this archive's local root. Existing matching files are retained; differing files must not be overwritten.

After restoring that cohort, reconstruct it from the original raw attempts:

```sh
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-reader-progress/linux-arm64-smoke/multi
```

For the full matched before/after controls, restore the corresponding `linux-x86_64/before`, `linux-x86_64/milestone4` or `macos-m4/before` cohort, then use `benchmarks/ownership_performance.py verify` or `render` with that path. Use `benchmarks/run_end_to_end.py` for `linux-x86_64/ordinary` and `benchmarks/source_selection_study.py` for `linux-x86_64/multi`. These commands reconstruct raw evidence before accepting summaries or rendering figures. Keep the original manifests and helper versions; another runtime or host is a new study.

The [predeclared plan](README.md) remains unchanged. The [report](REPORT.md) separates development screening, final matched controls, ordinary send and Source scaling. CI artifacts are temporary transfer copies; the maintainer archive is the permanent raw-data copy.
