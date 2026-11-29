# Step 5.2 Source Queue Set qualification

Framework **0.5.2** implements multi-input Strict and plain RoundRobin in both acknowledgment modes. This plan is frozen before collection. The measured candidate is the implementation commit containing this plan; evidence-only commits keep its exact SHA in every manifest. Baseline is milestone-4 integration **9dd8aadf6100fe395fd13bcaaa34b0c50949e348**, framework **0.4.43**.

## Frozen populations

| Host | Population | Attempts |
| --- | --- | ---: |
| Hosted Linux x86_64 | Same-host BASE/HEAD historical one-input public ID/send/status control, 64/256/1,024 bytes | 108 |
| Hosted Linux x86_64 | Current ordinary public-send matrix versus nanomsg | 207 |
| Hosted Linux x86_64 | Multi-input Source matrix versus nanomsg | 120 |
| Local native macOS ARM64 | Same-host BASE/HEAD one-input control, identical preset | 108 |
| Local native macOS ARM64 | Multi-input Source matrix versus nanomsg | 120 |
| Hosted Linux ARM64 | Multi-input correctness smoke | 20 |
| Hosted macOS ARM64 | Multi-input correctness smoke | 20 |
| Local native macOS ARM64 | New-worker preflight correctness smoke | 20 |

The **723 planned attempts** include **60 short correctness smokes**, which provide no tail-latency claim. Preserve every attempted run, including failures, in a separately identified cohort. Any follow-up population requires an explicit plan before collection. Build both paired binaries before timing; keep builds, rendering and archive copies outside local measured windows.

The 120-attempt Source matrix uses 1/2/4/8 inputs, distinct producers or a shared producer log, Strict/RoundRobin with required/none acknowledgment and classic nanomsg 1.3.0 PUSH/PULL. Each input sends 4,096 warmup and 16,384 measured messages of 64 bytes through eight-slot Angaria Queues. Five profiles run in three fixed cyclic rotations, not a fully balanced five-position schedule. Warmup drains before the common measured start. Equal priority and saturated offers do not prove all inputs are simultaneously ready or discriminate Strict priority behavior; deterministic tests cover those contracts.

Report verified completed throughput, per-input publication-to-receive p50/p99 and required-mode acknowledgment latency separately. Do not pool inputs or runs. CPU is each role's local measured-loop window and excludes post-DONE nanomsg background drain. The two transports differ: Angaria records replay and optionally application acknowledgments; nanomsg does neither. Ordinary public send and historical status-lookup controls remain distinct workloads.

Collectors retain exact commands, process transcripts, raw binary rows, source/build/dependency hashes and all failures. Independently reconstruct archives before rendering. Keep raw data on the maintainer NAS under `/Volumes/Angaria/benchmarks`, reread and verify copied bytes before publishing compact plots/reports/checksum catalogs. No hosted wall-clock threshold gates CI.
