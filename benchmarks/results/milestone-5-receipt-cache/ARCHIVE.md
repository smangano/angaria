# Raw evidence and restoration

Archive ID: **`2026-11-29-52cdfec7ec1b`**. Measured final implementation: **`52cdfec7ec1be36ac7066b16c164d19c354e61f1`**, framework **0.5.2**. The [restoration catalog](archive-catalog.json) identifies omitted payloads by original path, archive path, bytes and SHA-256, and binds the archive-index checksum. The private NAS location is not stored in this repository.

The final qualification contains **484 attempts**, including 40 short correctness-only ARM smokes. Three separately declared Linux screening probes contribute **108 attempts**. Another **336 completed superseded attempts** are retained outside the headline comparisons. The interrupted `fd5fe42` Linux comparison retains **87 complete original attempt archives** and its in-flight attempt directory, including all 14 files. These populations total **1,015 compressed attempt archives**, plus the incomplete attempt files. Every original manifest remains unchanged; no unfavorable observation or interrupted evidence is discarded. The [report](REPORT.md) separates final results, screening, superseded populations and failed/canceled verification runs.

Raw samples, original logs, helper sources, seven measured-source snapshots and the entire superseded `retained/` tree are archive-only. Compact final reports, plots, provenance and checksums remain in Git. Publication requires an independent size/SHA-256 reread of every copied NAS file before compact outputs and the catalog appear here. The copied payloads and restoration mappings preserve the original source, workload, input and host boundaries.

Follow the [restoration guide](../README.md#restore-archived-evidence) with this study's catalog. For a small verification, select `milestone-5-receipt-cache/linux-arm64-smoke/multi` and pass `benchmarks/results/milestone-5-receipt-cache/archive-catalog.json` as the guide command's second argument. Set `ANGARIA_BENCHMARK_ARCHIVE` to this archive's local root. Existing matching files are retained; differing files must not be overwritten. Then reconstruct those original raw attempts:

```sh
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-receipt-cache/linux-arm64-smoke/multi
```

Restore the corresponding `linux-x86_64/before`, `linux-x86_64/milestone4` or `macos-m4/before` cohort before running `benchmarks/ownership_performance.py verify` or `render` with its path. Use `benchmarks/source_selection_study.py` for the full `linux-x86_64/multi` family. These commands reconstruct raw evidence before accepting summaries or rendering figures. Keep the recorded source/helper versions; a different runtime or host is a new study. Retained and interrupted evidence is not a substitute for a complete final comparison.

The [predeclared plan](README.md) remains unchanged. CI artifacts are temporary transfer copies; the maintainer archive is permanent raw-data retention.
