# Step 5.5 evidence and restoration

Archive ID `2026-11-29-step-5-5-linux-arm64` contains the original Linux attempts, exact source patches, cohort files and qualification logs. The [archive catalog](archive-catalog.json) identifies restoration payloads by path, byte size and SHA-256. The [qualification report](REPORT.md) distinguishes the timing cohorts and the correctness-only preflight.

The permanent archived copy sits beside Steps 5.3 and 5.4 in the maintainer benchmark archive. All **557 payloads** were reread from the archive and SHA-256 verified with `ARCHIVE-SHA256SUMS`, including the [macOS CTest and guard logs](MACOS-GUARDS.md). The original `SHA256SUMS` separately verified the 384 Linux restoration payloads, which comprise 382 original attempts and two source patches. The archive directory stays local.

| Checksum manifest | SHA-256 |
| --- | --- |
| `ARCHIVE-SHA256SUMS` | `b9bfe538d5e2124e638ac4de8faf4c4f621d638311819e1515f72e9a21610313` |
| `SHA256SUMS` | `d08fdbcaf2e4971d2fff3c1c355219cab7cc76e3d1d79d5801a06f0a2a7b9702` |

To rebuild the source snapshots, start from the staging commit `4d42c0dccb91ee2ce077cf8cd48cef0a12a50c93` and apply `sources/control-adapter.patch` from the archive study directory. The candidate adds `sources/weighted-candidate.patch` on top of that adapter. The source hashes in each archived manifest pin the measured files, and the compact provenance records the compiler settings, pinned dependencies and link commands.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the archive root. Follow the [restoration procedure](../README.md#restore-archived-evidence) with `milestone-5-weighted-selection` as the collection and `benchmarks/results/milestone-5-weighted-selection/archive-catalog.json` as the catalog. After restoration, reconstruct the raw evidence:

```sh
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-weighted-selection/linux-weighted
```

Repeat for each cohort being reviewed. The `render` command also reconstructs every raw attempt before generating plots.
