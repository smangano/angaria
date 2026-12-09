# Source receive/ACK hot-path optimization qualification

Framework **0.5.2**, further commits in PR #76 on `milestone-5-2`. This plan is recorded before measurement. Compare the frozen candidate against **251f21735edea5f4e23fd22b23d4e40f8d23e6b7** (the unoptimized multi-input PR head), and independently against **9dd8aadf6100fe395fd13bcaaa34b0c50949e348** (milestone 4 integration, 0.4.43). Keep those controls separate.

| Host | Population | Attempts |
| --- | --- | ---: |
| Linux x86_64 | Matched pre-optimization/HEAD one-input control | 108 |
| Linux x86_64 | Matched milestone-4/HEAD one-input control | 108 |
| Linux x86_64 | HEAD ordinary public-send full matrix versus nanomsg | 207 |
| Linux x86_64 | HEAD Source 1/2/4/8-input shared/distinct matrix versus nanomsg | 120 |
| Local native macOS ARM64 | Matched pre-optimization/HEAD one-input control | 108 |
| Local native macOS ARM64 | Matched milestone-4/HEAD one-input control | 108 |
| Local native macOS ARM64 | HEAD Source 1/2/4/8-input shared/distinct matrix | 120 |
| Hosted Linux ARM64 | Source worker correctness smoke | 20 |
| Hosted macOS ARM64 | Source worker correctness smoke | 20 |

Total: **919 planned attempts**, including **40 correctness-only smokes**. Build all three revisions before timing on a host. Run populations sequentially without concurrent builds, plotting, archive copying or other timed populations. The paired `closeout` preset retains six adjacent BASE/HEAD pairs for each of three payloads and both Angaria modes plus nanomsg. It keeps the historical ID/send/status workload identical across revisions. Ordinary successful-send and multi-input workloads remain separate and provide no historical-workload speedup claim.

Use the existing collectors, strict raw reconstruction and workload definitions from [step 5.2 qualification](../milestone-5-source-selection/README.md). Source cases retain three cyclic profile rotations and per-input quantiles; do not pool input/run latency samples. Record every attempt, failure and outlier. Compare revisions only on the same host; older multi-input measurements remain historical context, not a matched optimization delta. Report delivery and acknowledgment p50/p99, verified completed throughput, full observed ranges and any remaining regression. The expected direction is reduced receive/ACK cost without weakening ownership, validation, replay or recovery guarantees. No timing threshold gates hosted CI.

Keep bulky raw data and original process/control logs in the maintainer benchmark archive. Independently reread copied bytes before publishing reports, figures, provenance and a restoration catalog. The archive root stays private. Review existing primer examples for preserved public behavior; this optimization adds no public API or storage format.
