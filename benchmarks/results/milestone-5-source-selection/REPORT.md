# Multi-input Source Queue Sets: step 5.2 qualification

**Pre-optimization snapshot.** The [same-PR receive/ACK optimization study](../milestone-5-source-hot-path/REPORT.md) measures the later implementation against this PR head and separately against milestone 4. The original observations below remain unchanged.

Framework **0.5.2** adds Strict and plain RoundRobin fan-in with replay and optional acknowledgments. All **723 predeclared attempts** completed and were retained, including 60 correctness-only smokes. The feature has measurable costs: acknowledged one-input throughput falls on both hosts, unacknowledged one-input latency rises on Linux, and shared-log fan-in scales less well than distinct logs. This is a feature qualification with known regressions, not a universal speedup claim.

Measurement source: **8d482759192d169f4c9c1cd288d6512207d943cf**. Paired baseline: **9dd8aadf6100fe395fd13bcaaa34b0c50949e348**, framework **0.4.43**. Both revisions were built before paired timing. Runtime, worker and collection logic stayed frozen. A later render-only change sets nonnegative latency bounds and records its script SHA256 in each multi-input `figures.json`; it changes no samples. Original renderer plots remain in the external archive.

## Matched one-input control

Historical public ID/send/status/receive workload, H=8,192, K=8, 16,384 measured after 4,096 warmup. Each percentage below is the median of six adjacent same-round HEAD/BASE ratios. Full ranges and all individual pairs remain in the [Linux tables](linux-x86_64/TABLES.md) and [macOS ARM64 tables](macos-m4/TABLES.md). Positive latency changes and negative throughput changes are regressions.

| Host | Bytes | Mode | Completed throughput change | Delivery p50 change | Delivery p99 change |
| --- | ---: | --- | ---: | ---: | ---: |
| Linux x86_64 | 64 | None | -0.35% | +16.87% | +11.66% |
| Linux x86_64 | 64 | Required | -19.32% | +26.36% | +25.85% |
| Linux x86_64 | 256 | None | +1.55% | +20.44% | +43.51% |
| Linux x86_64 | 256 | Required | -16.00% | +21.49% | +26.01% |
| Linux x86_64 | 1024 | None | +1.73% | +27.02% | +3.13% |
| Linux x86_64 | 1024 | Required | -10.12% | +13.41% | +12.81% |
| macOS ARM64 | 64 | None | +1.48% | +0.00% | -8.33% |
| macOS ARM64 | 64 | Required | -20.01% | +30.95% | +37.22% |
| macOS ARM64 | 256 | None | +2.70% | +0.00% | -7.14% |
| macOS ARM64 | 256 | Required | -14.78% | +20.00% | +29.67% |
| macOS ARM64 | 1024 | None | -3.17% | +33.33% | +2.89% |
| macOS ARM64 | 1024 | Required | -4.38% | +33.33% | +215.83% |

Linux required-mode throughput decreases in **all six pairs at every payload size**. At 64 bytes, median throughput is 804.55K → 647.91K completed messages/s; delivery p50 is 9.62 → 12.16 µs and p99 is 18.22 → 22.93 µs. None throughput is approximately flat, but p50 increases by about 0.21, 0.31 and 0.94 µs at 64/256/1,024 bytes. The Linux hosted machine reports four logical CPUs; these are workload-specific measurements, not hardware-independent limits.

macOS ARM64 required-mode 64/256-byte throughput decreases in all six pairs too. Its 1-KiB acknowledged delivery p99 median rises from 31 to 98 µs; retain that unfavorable result rather than describing macOS ARM64 performance as unchanged. macOS ARM64 timestamps in these runs have microsecond quantization, so short latency percentages need their absolute values.

## Multi-input workload

The following tables use ordinary successful public send, distinct from the historical status-lookup control above. Every input offers 4,096 live warmup plus 16,384 measured 64-byte messages through eight-slot Angaria Queues. Three cyclic rotations exercise five profiles: RoundRobin and Strict in each acknowledgment mode, plus pinned classic nanomsg 1.3.0 PUSH/PULL. Priorities are equal. Saturated concurrent offers do not establish simultaneous readiness or prove Strict priority discrimination; deterministic tests cover unequal priorities, ignored RoundRobin priorities, empty/rejoining inputs and FIFO.

Cells below are medians of three independent aggregate completed-throughput observations, in **million messages/s**. Full observed ranges, every input’s p50/p99 and separate acknowledgment quantiles appear in the linked cohort tables and plots. No input or run latency samples are pooled.

| Host | Producer layout | Inputs | RR None | Strict None | RR Required | Strict Required | nanomsg |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux | distinct | 1 | 1.202 | 1.203 | 0.675 | 0.677 | 0.935 |
| Linux | distinct | 2 | 0.924 | 0.902 | 0.484 | 0.470 | 1.235 |
| Linux | distinct | 4 | 0.855 | 0.833 | 0.464 | 0.448 | 1.248 |
| Linux | distinct | 8 | 0.765 | 0.710 | 0.433 | 0.404 | 1.221 |
| Linux | shared | 1 | 1.187 | 1.190 | 0.678 | 0.671 | 0.925 |
| Linux | shared | 2 | 1.010 | 0.980 | 0.608 | 0.593 | 0.970 |
| Linux | shared | 4 | 0.777 | 0.741 | 0.510 | 0.492 | 0.996 |
| Linux | shared | 8 | 0.518 | 0.457 | 0.383 | 0.343 | 1.059 |
| macOS ARM64 | distinct | 1 | 1.496 | 1.398 | 0.919 | 0.831 | 1.600 |
| macOS ARM64 | distinct | 2 | 2.111 | 2.081 | 1.033 | 1.059 | 3.719 |
| macOS ARM64 | distinct | 4 | 2.167 | 2.087 | 1.031 | 0.985 | 3.813 |
| macOS ARM64 | distinct | 8 | 1.791 | 1.725 | 0.873 | 0.837 | 3.448 |
| macOS ARM64 | shared | 1 | 1.476 | 1.465 | 0.893 | 0.902 | 1.462 |
| macOS ARM64 | shared | 2 | 1.410 | 1.418 | 0.818 | 0.807 | 1.587 |
| macOS ARM64 | shared | 4 | 1.163 | 1.066 | 0.674 | 0.638 | 1.626 |
| macOS ARM64 | shared | 8 | 0.911 | 0.779 | 0.589 | 0.498 | 1.710 |

On Linux, one-input RoundRobin/None reaches **1.202M/s**, versus **0.935M/s** for nanomsg in this specific new workload. At eight distinct producer processes, it reaches **0.765M/s** versus **1.221M/s**; its per-input p99 medians are about 107 µs versus about 2.4 ms. The transports have different buffering and backpressure, so the latter is not an equal-buffering latency win. With one producer/log shared across eight inputs, RoundRobin/None reaches **0.518M/s** versus **1.059M/s**, with per-input p99 medians of 137–138 µs versus 124–133 µs for nanomsg. Shared-stream scanning is a concrete performance target.

Distinct means N producer processes plus one consumer. Shared means one producer process with N Angaria Queue writers sharing its log; nanomsg uses N PUSH sockets in that process feeding one PULL socket. Angaria records replay and Required adds application acknowledgment; nanomsg does neither. The four-CPU Linux runner is oversubscribed at eight distinct producers. Spin waiting, buffering, producer scheduling and routing costs therefore remain relevant, without this study attributing a causal percentage to any of them.

### Linux latency and throughput plots

![Shared-log completed throughput](linux-x86_64/multi/shared-aggregate_completed_per_second.png)

![Shared-log per-input p99](linux-x86_64/multi/shared-delivery_p99_us.png)

[Distinct-log throughput](linux-x86_64/multi/distinct-aggregate_completed_per_second.png) · [distinct-log p99](linux-x86_64/multi/distinct-delivery_p99_us.png) · [shared-log p50](linux-x86_64/multi/shared-delivery_p50_us.png) · [distinct-log p50](linux-x86_64/multi/distinct-delivery_p50_us.png)

[macOS ARM64 throughput](macos-m4/multi/shared-aggregate_completed_per_second.png) · [macOS ARM64 per-input p99](macos-m4/multi/shared-delivery_p99_us.png) · [full macOS ARM64 tables](macos-m4/TABLES.md)

## Current ordinary one-input matrix

Linux also retains all **207** planned ordinary-send attempts: 64/256/1,024-byte saturation, one/64-slot credit, history length, pacing, a paused consumer and the longer cohort. [Full tables](linux-x86_64/TABLES.md#linux-x86_64ordinary) preserve each workload. At saturation/64, None completes 1.148M/s with p50 6.51 µs and p99 13.81 µs; Required completes 0.642M/s with 12.57/24.12 µs, while nanomsg completes 0.896M/s. At 100K/s pacing, delivery p50 is 1.41/1.72 µs for None/Required versus 7.65 µs for nanomsg. These are current workload observations; comparing them to the historical status-lookup control is not a code speedup.

## Cost assessment and follow-up

A full Strict required receive-and-ACK now copies nominally **1,680 bytes** of operation-image/Source/Input/receipt/group state, versus **800 bytes** in the former one-input protocol, excluding unchanged selector/applied publications. Issue and ACK remain two operations with unchanged commit/fence counts. Four additional Input-state reads repeat local ownership checks/copies, and validation checks the split state’s consistency. Generic finite-cut bookkeeping also remains at one input, although priority searching is bypassed. This establishes extra logical CPU/store work and a credible hypothesis for the small-message cost; it does **not** establish physical I/O, cache misses, cache contention or a causal fraction. No power-loss guarantee or synchronous per-message disk flush is implied.

The current format makes multi-input recovery explicit and bounded, preserving one Source-wide pin, independent input FIFO/protected heads and restart scheduling without a Session gate. Correctness coverage and finite completion qualify this implementation, but the measured latency and ACK-throughput regressions remain open performance work. Before adding more selection machinery, prioritize reuse of already loaded Input after-states and investigate Source-image copying/validation. Neither candidate requires relaxing replay or acknowledgment guarantees. Profile shared-log routing separately; waiting/notification remains milestone 7. No lock-free redesign follows from these data.

Mostly-idle/skewed loads, unequal-priority service/starvation measurements, broader restart/catch-up combinations, Fair/WeightedRandom and loss remain the owning later milestone-5 steps. These saturated equal-priority results are not final milestone-wide performance coverage. CPU values are each role’s local measured-loop window and exclude post-DONE nanomsg background drain; do not infer complete transport CPU savings from them.

## Verification and retention

Ordinary strict Release passes **786/786** checks locally; diagnostics strict Release passes **783/783**. New evidence tests pass nine independent suites. Public tests cover 1/2/4/8 inputs, both modes, shared/distinct producers, headers/copying, pin/release/stale tokens and restart. Private tests include actual process-interruption and independent golden/corruption checks. Hot-path guards cover allocation, native metadata/mapping work, Session gate use and actual Linux PID calls. Primer lesson 19 executes both policies through public calls.

[Linux CI](https://github.com/smangano/angaria/actions/runs/46217316827), [native Linux/macOS ARM64](https://github.com/smangano/angaria/actions/runs/46217316840) and [performance qualification](https://github.com/smangano/angaria/actions/runs/46217317647) passed for the measured source. Standard supported-profile CI is repeated for the final evidence/renderer commit; the PR records that exact head. No wall-clock timing threshold gates correctness.

The [frozen plan](README.md), [transfer audit](checks/transferred-evidence-audit.json), original manifests, source/build/dependency hashes and complete tables identify all **723 attempts**, with **zero failed or excluded attempts**. Original raw/control evidence was independently reconstructed on each collection host before rendering; all transferred raw archives were then SHA256-checked. Corrected full Source figures are reconstructed again locally. The [archive catalog](archive-catalog.json) records byte-verified permanent retention under archive ID **2026-11-28-8d482759192d** and restores omitted payloads. The archive root remains private. CI artifacts are temporary transfer copies, not permanent storage.

Restore catalog-listed files without overwriting maintained reports, then run:

```sh
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-5-source-selection/linux-x86_64/paired
python3 -B benchmarks/run_end_to_end.py verify benchmarks/results/milestone-5-source-selection/linux-x86_64/ordinary
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-source-selection/linux-x86_64/multi
python3 -B benchmarks/source_selection_study.py render benchmarks/results/milestone-5-source-selection/linux-x86_64/multi
```
