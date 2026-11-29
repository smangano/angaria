# Fair Source selection evidence archive

Archive ID `2026-11-29-step-5-4-linux-arm64` contains **356 original attempt archives** and **four source patches**. The raw observations include the 12 preflight attempts, 96 baseline attempts, 168 initial candidate attempts, 60 post-review attempts and 20 alternating Strict regression probes. See the [study report](REPORT.md) for the workload and findings. The [catalog](archive-catalog.json) gives the expected sizes, SHA-256 digests and original paths. Source patches apply to milestone staging `6fcc40353b3209188c7656065124a700c960c1db`. The measured snapshot hashes in the manifests refer to disposable Git commits and the source hashes identify the exact files.

The permanent copy is in the maintainer benchmark archive beside Step 5.3. All **573 payloads** were reread from the NAS and SHA-256 verified. The original `SHA256SUMS` covers the 360 Linux payloads in the restoration catalog. `COHORT-SHA256SUMS` covers 180 additional cohort files, including manifests, summaries and build provenance. `SUPPLEMENTAL-SHA256SUMS` covers another 33 files, including the Linux qualification logs, the archive index, and the [macOS guard and CTest logs](MACOS-GUARDS.md). The private NAS mount path stays local.

| Checksum manifest | SHA-256 |
| --- | --- |
| `SHA256SUMS` | `327c93224ca95f54a6a592f9d2286667f40da634a6f7e2c28eb650a97c8e27f9` |
| `COHORT-SHA256SUMS` | `54386550a56dd02750c5780124211281efe60fef6535dc3e78614221b40f71b6` |
| `SUPPLEMENTAL-SHA256SUMS` | `91f066478747d7074ac6c968490235ffb97c625442b9940d2da973ae83d8e34c` |

Set `ANGARIA_BENCHMARK_ARCHIVE` to the copied archive root. Use the [benchmark restore procedure](../README.md#restore-archived-evidence) with this study's catalog as the second argument and `milestone-5-fair-selection` as the collection. Then run strict reconstruction against each restored cohort:

```sh
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-fair-selection/linux-confirmation
```

The `render` command also reconstructs raw attempts, then regenerates the plots. To reproduce the precise historic collector and executable build, use the recorded source patch and reported CMake configuration. Successful reconstruction compares the archived raw events, process commands and samples with the stored attempt records and derived summaries.
