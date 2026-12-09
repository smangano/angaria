# Reader reuse and operation-specific progress qualification

Framework **0.5.2**, further changes on `milestone-5-2` / PR #76. This plan is recorded before collection. BASE is **84a0232ee78d0d36eb4b118a5164b16334c7c882**, the prior optimized PR head. The separate original milestone-4 control is **9dd8aadf6100fe395fd13bcaaa34b0c50949e348**, framework **0.4.43**. Record the exact candidate SHA in each manifest and retain different candidate probes separately.

A **36-attempt Linux development probe** uses the existing paired `ownership` preset: six adjacent BASE/HEAD pairs for the 64-byte status-lookup workload, both Angaria acknowledgment modes and nanomsg. Inspect this complete cohort before launching full qualification. Any repeated probe receives its own pre-timing declaration and retained output, including failures; it is never pooled with another probe or host. The first probe plus the final populations below total **727 planned attempts**.

| Final population | Attempts |
| --- | ---: |
| Linux x86_64: matched prior-head/HEAD one-input control | 108 |
| Linux x86_64: matched milestone-4/HEAD one-input control | 108 |
| Linux x86_64: HEAD ordinary public-send matrix | 207 |
| Linux x86_64: HEAD 1/2/4/8-input shared/distinct producer Source matrix | 120 |
| Local native macOS ARM64: matched prior-head/HEAD one-input control | 108 |
| Hosted Linux ARM64: Source correctness smoke | 20 |
| Hosted macOS ARM64: Source correctness smoke | 20 |

The **691-attempt final qualification** includes 40 short correctness smokes, which make no tail-performance claim. Linux is the primary latency/throughput target. The matched macOS ARM64 control evaluates both modes at 64/256/1,024 bytes; ordinary native CI retains full public multi-input, crash/recovery and primer correctness coverage. Full Linux Source measurements cover multi-input runtime changes. Older Mac/multi-input studies remain historical context rather than matched deltas.

Build both revisions (and milestone 4 for its separate control) before timing on each host. No builds, plotting, archive copying or concurrent timed populations run during local timing. The paired `closeout` preset retains six adjacent same-host BASE/HEAD pairs for each of three payloads and both Angaria modes plus nanomsg. Historical ID/send/status, ordinary successful-send and multi-input workloads remain separate. Report verified completed throughput and per-run delivery/ACK p50/p99, full observed ranges, worse-pair counts and all remaining regressions. Source inputs retain separate quantiles rather than pooled samples.

Reader guards count actual tail acquisitions and actual record decodes, with instrumentation compiled out of IPC builds. Tests cover forged/unacquired cuts, stale/split boundaries, later appends, corrupted records and ordinal/Queue continuity. Progress operation tests retain exact token/actor/sequence/capacity/reference/cursor checks, live receipt-byte validation, canonical bytes and every interruption boundary. The expected direction is less duplicated hot-path work with the existing replay/acknowledgment guarantees and current formats.

Use the existing collectors and strict raw reconstruction. Keep every original attempt and failure on the maintainer archive, independently reread copied hashes before publishing compact reports/plots/provenance and a restoration catalog, and keep the archive root private. No hosted wall-clock threshold gates correctness. Maintain the primer's public behavior; no new public API is introduced by these internal changes.
