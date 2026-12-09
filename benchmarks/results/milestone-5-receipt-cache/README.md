# Processing-receipt cache qualification

Framework **0.5.2**, further commits in PR #76 on `milestone-5-2`. This plan is recorded before measurement. The direct baseline is **1126c47c6b4182c29691ab61b6f4916e37efe9e8** (the pre-cache runtime, also 0.5.2). Linux separately compares the selected candidate against milestone 4 integration **9dd8aadf6100fe395fd13bcaaa34b0c50949e348**, version 0.4.43. Each collector records the exact measured source SHA; later evidence commits retain that identity.

## Scope and expected behavior

A **processing receipt** records an acknowledged delivery's issuance and processing state. The proposed cache holds its decoded fields and an independent canonical 64-byte encoding while the same Source owns the same pin. A **pin** is the Source's one outstanding acknowledged delivery. See the [Source contract](../../../docs/source-selection-contract.md) and [acknowledged progress](../../../docs/recorded-acknowledged-progress.md).

Every acknowledge/release compares all 64 live receipt bytes with that retained encoding before reusing the decoded fields. The expected bytes are never refreshed from a corrupt working row. Any alteration, including a reserved byte, must still fail. Cache context includes the committed pin/generation, consumer identity, input, Queue sequence and issuance. Committed transitions, generic progress commits, recovery and uncertain outcomes invalidate or rebuild the cache at the appropriate boundary. Explicit receipt inspection and cold recovery retain full decoding. Tests cover every byte 0–63 for both acknowledge and release, reissue and interrupted publication. Diagnostic counters distinguish receipt comparisons from full receipt decodes and compile out of ordinary timing builds.

The expected direction is lower Required-mode resolution cost, lower delivery/processing-acknowledgment latency and higher verified completed throughput. Acknowledgment-free (`None`) profiles remain controls. This change introduces no public API, storage-format or delivery/replay guarantee change, and proposes no relaxation of live receipt-corruption detection. The primer is reviewed for preserved public behavior; its API examples need no change for this internal optimization.

## Screening before final qualification

The first frozen candidate receives a **36-attempt Linux x86_64 probe** before the larger qualification is requested. Use the existing paired `ownership` preset: 64-byte messages, both Angaria acknowledgment modes and nanomsg, six adjacent BASE/HEAD pairs per profile. Both binaries are built before measurement. The probe is a complete screening population, separate from final confirmation.

The first probe is retained as `linux-probe-1/before`. Any additional probe is declared before collection, has its own source SHA/run/proof and path (`linux-probe-2/before`, etc.), and is preserved even if unfavorable, failed or superseded. An older probe's SHA is not relabeled as the final candidate. No partial or failed population supplies headline timing metrics.

## Final populations

| Host | Population | Attempts |
| --- | --- | ---: |
| Linux x86_64 | Matched pre-cache/HEAD one-input control, 64/256/1,024 bytes | 108 |
| Linux x86_64 | Matched milestone-4/HEAD one-input control, same preset | 108 |
| Linux x86_64 | HEAD Source 1/2/4/8 inputs, distinct/shared producers, both policies and acknowledgment modes, versus nanomsg | 120 |
| Local native macOS ARM64 | Matched pre-cache/HEAD one-input control, 64/256/1,024 bytes | 108 |
| Hosted Linux ARM64 | Source-worker correctness smoke | 20 |
| Hosted macOS ARM64 | Source-worker correctness smoke | 20 |

The final family totals **484 attempts**, including **40 short correctness-only smokes**. Together with the first screening probe, the initial declared total is **520 attempts**. Additional declared probes remain separate and increase the retained planned total by 36 each.

The paired `closeout` preset retains six adjacent BASE/HEAD pairs for each payload and both Angaria modes plus nanomsg. This is the historical public ID/send/status workload. The Source matrix uses 64-byte messages, 4,096 live warmup plus 16,384 measured messages per input, eight-slot Angaria Queues, equal priorities, plain RoundRobin/Strict and three cyclic profile rotations. Equal offered counts do not establish simultaneous readiness or unequal-priority behavior. Preserve per-input delivery/processing-acknowledgment quantiles and full observed run ranges.

This cache affects Required resolution. The matched one-input controls and Source matrix exercise that path while retaining None-mode controls. The prior 207-attempt ordinary-send matrix remains historical context; it is not repeated or presented as a current measurement. Public/runtime tests continue to cover ordinary successful sends, ownership, FIFO, release, optional acknowledgment and replay.

## Execution and interpretation

Use `.github/workflows/receipt-cache-qualification.yml`: label `qualify-receipt-cache-probe` (or dispatch `mode=probe`) for screening, then `qualify-receipt-cache` (`mode=full`) after inspecting the probe. The full Linux job collects 108 + 108 + 120 attempts; the macOS ARM64 108 comparison is collected locally with the same paired preset. Hosted native jobs supply 20 + 20 correctness smokes. No macOS x86_64 run is requested.

Build every needed binary before a host's first timing window. Use Release builds with diagnostics and Cachegrind disabled for timing; deterministic diagnostic guards run separately. Collect populations sequentially without concurrent builds, rendering, archive copying or another timed population. Retain exact source/build/dependency hashes, commands, process/control transcripts, all raw samples, every original attempt and all failures. Report direct latency and verified completed throughput, p50/p99/full ranges, remaining Linux differences from milestone 4 and candid macOS ARM64 regressions. Compare implementations only within a same-host matched cohort; do not subtract percentages across cohorts or infer current speedups from older host runs.

The existing collectors perform strict sample/control validation and archive reconstruction. Table/summary publication authenticates successful original-run reconstruction proofs and every transferred archive SHA256, then binds derived tables to those reports. It does not replace reconstruction with a summary-only claim or decompress the same already reconstructed paired populations unnecessarily. No hosted wall-clock threshold gates correctness.

Keep raw data and original logs in the maintainer archive. Archive copying and independent destination rereading use at most four workers over disjoint files, after all timing has ended. Each file retains its size/SHA256 and durable-copy checks; publish the archive snapshot atomically only after all copies and rereads validate. A failed run leaves its partial evidence for inspection. Preserve the predeclared README, all failed/probe variants and the restoration catalog; an existing archive/catalog is never overwritten. Small reports, plots, provenance and checksum catalogs remain in Git, following the [archive policy](../README.md).
