# Milestone 6 final native qualification

Framework **0.6.7** adds a public five-process trading simulation and completes the Step 6.7 qualification of Publishing Queue Sets. All measurements and strict tests reference source `2b00b0d52bcf32ad94e8fca74ab7ed3e2a699202`. The freshly built staging control is **0.6.6**, `ae479fb`, the merge of Step 6.6. Step 6.7 adds the simulation, validation and documentation. The expected direction for existing workloads is comparable latency and throughput on the same host.

## Application and correctness

The independent MarketData, Strategy, Risk, Exchange and Audit processes use the public Session, Registry, QueueWriter and Queue Set APIs. The coordinator verifies an actual full one-credit Audit order route, all-destination rejection, Partial acceptance and retry, publisher replacement, duplicate audit work after consumer replacement, ring reuse and producer-log exhaustion. The loss-enabled profile observes an exact gap on both quote routes. Each run verifies 16 accepted quotes, three orders, two executions and eight unique audit effects. Each host verified all eight combinations of all-destination or Partial Orders, recover-from-log or AllowLoss quotes, and Strict or Fair selection. Reopening Audit returned an empty Source and preserved the audit trace. Both native hosts passed **1,204/1,204** strict Release tests with diagnostics enabled. The [completion review](../../../docs/milestones/milestone-6-completion.md) connects the full milestone guarantees to the test suites and the runnable lesson.

## Normal Publishing fan-out

The full matrix runs on each host with **1, 2, 4 or 8 destinations**, **64, 256 or 1,024 payload bytes**, and **six balanced repetitions** of native Required, native None and classic nanomsg 1.3.0 IPC. Each attempt uses a fresh Session, 8,192 drained preload publications, 4,096 warmup and 16,384 measured logical publications. Reliable Angaria routes each use eight credits. The nanomsg comparator uses a PUSH/PULL pair for each destination and verifies the same logical publication in every copy. Each verified publication counts once after all destinations complete. Last-delivery p99 ends at the last verified destination. Required acknowledgment rate and tail end when every destination reports processing completion. Tables show medians of completed attempts. The raw summaries retain per-destination p50/p99, producer API cost, CPU, retries and log growth.

On Linux ARM64, Angaria's verified throughput exceeded nanomsg in **9/12 Required** and **12/12 None** cells. Last-delivery p99 was lower in **2/12 Required** and **6/12 None** cells.

On macOS ARM64, Angaria's verified throughput exceeded nanomsg in **8/12 Required** and **9/12 None** cells. Last-delivery p99 was lower in **8/12 Required** and **11/12 None** cells.

[Archived figure · Matched 256-byte Publishing throughput and last-destination p99](../HISTORICAL-FIGURES.md#milestone-6-final-qualification)

The figure uses logarithmic latency axes. Its vertical bars show the observed range across the six attempts.

### Verified fan-out throughput

| Host | Destinations | Payload (B) | Required (k pub/s) | None (k pub/s) | nanomsg (k pub/s) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | 1 | 64 | 398.1 | 679.9 | 518.0 |
| Linux ARM64 | 1 | 256 | 323.4 | 452.6 | 413.9 |
| Linux ARM64 | 1 | 1,024 | 185.2 | 228.4 | 209.2 |
| Linux ARM64 | 2 | 64 | 360.8 | 556.3 | 264.2 |
| Linux ARM64 | 2 | 256 | 292.2 | 418.2 | 227.2 |
| Linux ARM64 | 2 | 1,024 | 174.2 | 210.8 | 153.1 |
| Linux ARM64 | 4 | 64 | 339.5 | 448.5 | 105.4 |
| Linux ARM64 | 4 | 256 | 279.2 | 357.5 | 118.2 |
| Linux ARM64 | 4 | 1,024 | 168.1 | 188.8 | 91.6 |
| Linux ARM64 | 8 | 64 | 289.7 | 326.6 | 34.1 |
| Linux ARM64 | 8 | 256 | 233.2 | 267.0 | 32.6 |
| Linux ARM64 | 8 | 1,024 | 156.4 | 162.1 | 28.8 |
| macOS ARM64 | 1 | 64 | 594.3 | 735.8 | 658.3 |
| macOS ARM64 | 1 | 256 | 468.2 | 545.0 | 560.4 |
| macOS ARM64 | 1 | 1,024 | 253.7 | 276.6 | 349.4 |
| macOS ARM64 | 2 | 64 | 529.7 | 637.3 | 412.5 |
| macOS ARM64 | 2 | 256 | 414.0 | 507.2 | 364.4 |
| macOS ARM64 | 2 | 1,024 | 251.8 | 262.7 | 263.2 |
| macOS ARM64 | 4 | 64 | 477.9 | 534.3 | 253.2 |
| macOS ARM64 | 4 | 256 | 402.3 | 462.9 | 216.3 |
| macOS ARM64 | 4 | 1,024 | 239.6 | 253.7 | 158.4 |
| macOS ARM64 | 8 | 64 | 350.7 | 386.1 | 115.8 |
| macOS ARM64 | 8 | 256 | 325.0 | 331.6 | 107.3 |
| macOS ARM64 | 8 | 1,024 | 214.9 | 220.2 | 87.5 |

### Last-destination delivery p99

| Host | Destinations | Payload (B) | Required (µs) | None (µs) | nanomsg (µs) |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | 1 | 64 | 53.84 | 27.22 | 58.86 |
| Linux ARM64 | 1 | 256 | 50.78 | 31.78 | 44.38 |
| Linux ARM64 | 1 | 1,024 | 70.20 | 48.42 | 534.84 |
| Linux ARM64 | 2 | 64 | 50.16 | 33.02 | 31.38 |
| Linux ARM64 | 2 | 256 | 54.48 | 40.34 | 33.72 |
| Linux ARM64 | 2 | 1,024 | 74.30 | 50.52 | 34.42 |
| Linux ARM64 | 4 | 64 | 52.56 | 27.24 | 24.86 |
| Linux ARM64 | 4 | 256 | 55.18 | 31.50 | 31.24 |
| Linux ARM64 | 4 | 1,024 | 89.56 | 48.72 | 37.90 |
| Linux ARM64 | 8 | 64 | 59.92 | 40.74 | 53.26 |
| Linux ARM64 | 8 | 256 | 69.30 | 49.30 | 53.00 |
| Linux ARM64 | 8 | 1,024 | 76.02 | 48.04 | 59.06 |
| macOS ARM64 | 1 | 64 | 11.00 | 5.00 | 27.50 |
| macOS ARM64 | 1 | 256 | 32.00 | 9.50 | 19.50 |
| macOS ARM64 | 1 | 1,024 | 57.00 | 43.00 | 286.00 |
| macOS ARM64 | 2 | 64 | 14.00 | 7.00 | 48.00 |
| macOS ARM64 | 2 | 256 | 26.50 | 10.00 | 62.50 |
| macOS ARM64 | 2 | 1,024 | 61.00 | 48.50 | 54.50 |
| macOS ARM64 | 4 | 64 | 23.00 | 15.00 | 52.00 |
| macOS ARM64 | 4 | 256 | 40.50 | 15.00 | 52.00 |
| macOS ARM64 | 4 | 1,024 | 93.50 | 59.50 | 54.50 |
| macOS ARM64 | 8 | 64 | 42.50 | 22.50 | 83.50 |
| macOS ARM64 | 8 | 256 | 51.50 | 33.50 | 95.00 |
| macOS ARM64 | 8 | 1,024 | 116.50 | 48.00 | 98.50 |

## Credit pressure and a slow destination

Four destinations and 256-byte payloads. Each pressure cohort has six runs per profile. The one-credit case changes Angaria's reliable Queue capacity. The paused case keeps eight credits and stops the last consumer for 20 ms at publication 4,096. These tables separate delivery from completed processing.

| Host | Required case | Delivery throughput (k pub/s) | Last-delivery p99 (µs) | Acknowledged throughput (k pub/s) | Last-acknowledgment p99 (µs) | Producer credit retries (median) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | Eight credits | 279.2 | 55.18 | 279.2 | 57.64 | 15,922 |
| Linux ARM64 | One credit | 237.0 | 18.92 | 237.0 | 21.82 | 27,030 |
| Linux ARM64 | 20 ms consumer pause | 201.2 | 72.80 | 201.2 | 74.98 | 43,780 |
| macOS ARM64 | Eight credits | 402.3 | 40.50 | 402.3 | 41.00 | 15,703 |
| macOS ARM64 | One credit | 366.7 | 12.50 | 366.7 | 13.50 | 27,378 |
| macOS ARM64 | 20 ms consumer pause | 239.2 | 42.50 | 239.2 | 43.00 | 116,940 |

The worst last-destination delay in the paused cohorts was **20.12–20.20 ms** across profiles on Linux ARM64 and **30.02–30.04 ms** on macOS ARM64. A run's native p99 can be much lower than the largest observed delay from one pause.

## Same-host revision controls

The historical 0.6.3 full matrix was reconstructed from its original same-host archives. In separate Linux ARM64 measurement windows, two-destination 64-byte None delivery p99 was **20.16 µs** in 0.6.3, **30.96 µs** in the Step 6.6 matched study and **33.02 µs** in this final full matrix. macOS ARM64's 256-byte Required singleton p99 was **21.0 µs** in the historical study and **32.0 µs** in the final matrix, with overlapping ranges. The current interleaved controls measure the release comparison under the same run schedule. [Step 6.3 matrix](../milestone-6-public-publishing/REPORT.md) · [Step 6.6 matched control](../milestone-6-publishing-recovery/REPORT.md)

Both native Release builds produced 43 byte-identical runtime objects out of 44 against staging. The remaining object is `runtime_session.cpp.o`, which contains the generated framework version. The source trees have no changes under `src/` or `include/angaria/`. Each paired percentage is the median of the changes within the six same-host pairs.

| Host | 64-byte fan-out case | Paired verified-throughput change (%) | Paired last-delivery p99 change (%) |
| --- | --- | ---: | ---: |
| Linux ARM64 | 1 destination(s), Required | -0.5 | +18.8 |
| Linux ARM64 | 1 destination(s), None | +0.6 | -16.9 |
| Linux ARM64 | 2 destination(s), Required | -1.2 | +8.3 |
| Linux ARM64 | 2 destination(s), None | -2.3 | +5.1 |
| macOS ARM64 | 1 destination(s), Required | +3.9 | +0.4 |
| macOS ARM64 | 1 destination(s), None | -3.9 | +10.0 |
| macOS ARM64 | 2 destination(s), Required | -2.1 | -6.7 |
| macOS ARM64 | 2 destination(s), None | +2.1 | +6.2 |

Linux ARM64's 64-byte Required singleton fan-out p99 changed **+18.8%** in the main paired cohort and **−6.0%** in a separate 36-attempt confirmation. The confirmation's pair range was **−29.6% to +23.1%**. The two-destination Required p99 changed **+8.3%** on Linux ARM64 and **−6.7%** on macOS ARM64, with both signs across the pairs on each host.

The direct control reuses the singleton saturation and 64-credit cases. Each case runs six paired rounds with Required, None and nanomsg.

| Host | 64-byte direct case | Profile | Candidate throughput (k pub/s) | Candidate delivery p99 (µs) | Paired throughput change (%) | Paired delivery p99 change (%) |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Saturation | Required | 422.6 | 28.28 | -0.4 | -0.4 |
| Linux ARM64 | Saturation | None | 719.1 | 8.52 | -1.6 | -13.3 |
| Linux ARM64 | Saturation | nanomsg | 542.1 | 20.58 | -3.6 | +41.8 |
| Linux ARM64 | 64 credits | Required | 428.6 | 191.24 | +0.1 | +0.2 |
| Linux ARM64 | 64 credits | None | 735.2 | 13.90 | +0.8 | +15.2 |
| Linux ARM64 | 64 credits | nanomsg | 557.1 | 17.18 | +0.2 | -6.0 |
| macOS ARM64 | Saturation | Required | 837.7 | 11.00 | +1.5 | -7.7 |
| macOS ARM64 | Saturation | None | 1175.2 | 6.00 | +4.3 | +0.0 |
| macOS ARM64 | Saturation | nanomsg | 780.7 | 17.50 | -7.8 | -1.1 |
| macOS ARM64 | 64 credits | Required | 884.3 | 123.50 | -2.4 | +11.3 |
| macOS ARM64 | 64 credits | None | 1237.1 | 32.50 | -0.8 | -8.5 |
| macOS ARM64 | 64 credits | nanomsg | 761.2 | 22.50 | +0.4 | +44.5 |

The Linux ARM64 64-credit Required direct control measured **428.6 k pub/s** on each revision. Delivery p99 was **190.50 to 191.24 µs**, with a paired median change of **+0.2%** and a pair range of **−0.6% to +1.2%**. On macOS ARM64, the same candidate delivered **884.3 k pub/s** at **123.50 µs** delivery p99. Its paired p99 change was **+11.3%** with increases and decreases across pairs. The matched nanomsg controls also showed substantial tail variation.

## Partial acceptance

The 48-attempt four-destination cohort uses 256-byte payloads and 12,288 logical attempts per run. Completed publications count only the verified accepted subset. A fully rejected attempt has no completion.

| Host | Case | Ack | Verified publications per run | Delivered routes per run | Verified throughput (k pub/s) | Last-accepted delivery p99 (µs) |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | All eligible | Required | 12,288 | 49,152 | 248.0 | 15501.26 |
| Linux ARM64 | All eligible | None | 12,288 | 49,152 | 344.7 | 3678.99 |
| Linux ARM64 | One held full | Required | 12,288 | 36,864 | 246.5 | 16082.92 |
| Linux ARM64 | One held full | None | 12,288 | 36,864 | 349.8 | 4406.29 |
| Linux ARM64 | One held full + AllowLoss | Required | 12,288 | 36,864 | 224.8 | 21926.55 |
| Linux ARM64 | One held full + AllowLoss | None | 12,288 | 36,864 | 286.9 | 12029.06 |
| Linux ARM64 | All held full | Required | 0 | 0 | — | — |
| Linux ARM64 | All held full | None | 0 | 0 | — | — |
| macOS ARM64 | All eligible | Required | 12,288 | 49,152 | 429.4 | 973.00 |
| macOS ARM64 | All eligible | None | 12,288 | 49,152 | 421.4 | 832.50 |
| macOS ARM64 | One held full | Required | 12,288 | 36,864 | 427.7 | 985.00 |
| macOS ARM64 | One held full | None | 12,288 | 36,864 | 433.9 | 52.00 |
| macOS ARM64 | One held full + AllowLoss | Required | 12,288 | 36,864 | 369.9 | 4962.00 |
| macOS ARM64 | One held full + AllowLoss | None | 12,288 | 36,864 | 437.1 | 578.00 |
| macOS ARM64 | All held full | Required | 0 | 0 | — | — |
| macOS ARM64 | All held full | None | 0 | 0 | — | — |

In Linux ARM64's mixed Required case with an AllowLoss destination, last-accepted delivery p99 reached **21.93 ms**. The burst-sized AllowLoss window produced zero delivery gaps in this cohort. Every committing attempt retained **6,291,456 measured bytes** with one payload and four rows per publication. Fully rejected runs appended zero bytes. The loss-enabled application scenario separately exercises actual gaps.

## Recovery and catch-up

The 192-attempt paired process study uses matched uninterrupted and SIGKILL-plus-replacement workloads on both revisions. Its history and payload sweep covers 512 and 4,096 prior logical publications at 64 and 256 bytes. The 128-publication catch-up begins after writer readiness. Its last-delivery p99 starts at that catch-up boundary. The writer reopen and replacement transition are separately timed.

| Host | 256 B / 4,096 history | Replacement readiness (ms) | Writer reopen (ms) | Uninterrupted catch-up (k pub/s) | Replacement catch-up (k pub/s) | Uninterrupted last-delivery p99 (µs) | Replacement last-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | All destinations | 7.420 | 4.057 | 207.3 | 188.4 | 605.4 | 671.0 |
| Linux ARM64 | Partial retry | 9.875 | 6.879 | 110.5 | 68.0 | 1147.1 | 1865.4 |
| macOS ARM64 | All destinations | 4.614 | 1.312 | 651.4 | 618.4 | 193.5 | 204.5 |
| macOS ARM64 | Partial retry | 6.282 | 2.788 | 307.8 | 307.0 | 413.0 | 414.5 |

Linux ARM64's large Partial replacement case again slowed after writer readiness. The paired catch-up rate change relative to the uninterrupted process was **−38.6%** for 0.6.7. The same 0.6.6 profile fell from **108.3 to 49.2 k pub/s**. Across same-mode replacement pairs between versions, the throughput changes ranged from **−48.5% to +87.1%**. The Partial recovery workload drains filler messages and commits retry records in both modes.

## Archive capture and verified replay

The separate public-API benchmark times `LogArchive::capture_live` after a drained, verified workload. Full and Queue-filtered replay have their own intervals, including cursor setup and checks of the original payload, identity, acceptance rows and Queue sequence. Each host ran 48 matched attempts with histories of 512 and 4,096 logical publications plus one filler. The Partial workload accepts a real retry per logical publication and therefore has one additional physical record per publication. All capture pairs share the same byte reservation within each case.

| Host | Profile | Logical publications before filler | 0.6.6 capture (ms) | 0.6.7 capture (ms) | 0.6.7 producer replay (ms) | 0.6.7 Queue replay (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | All destinations | 512 | 0.360 | 0.351 | 0.465 | 0.475 |
| Linux ARM64 | All destinations | 4,096 | 1.912 | 1.922 | 3.635 | 3.835 |
| Linux ARM64 | Partial retry | 512 | 1.214 | 1.203 | 0.766 | 1.064 |
| Linux ARM64 | Partial retry | 4,096 | 8.886 | 8.849 | 6.232 | 8.782 |
| macOS ARM64 | All destinations | 512 | 0.188 | 0.194 | 0.177 | 0.180 |
| macOS ARM64 | All destinations | 4,096 | 0.809 | 0.801 | 1.398 | 1.448 |
| macOS ARM64 | Partial retry | 512 | 0.572 | 0.571 | 0.315 | 0.468 |
| macOS ARM64 | Partial retry | 4,096 | 3.914 | 3.821 | 2.644 | 3.781 |

Capture changes between framework versions had both signs in every matched case. The only replay changes whose individual Linux ARM64 pairs kept the same sign were the 4,096-publication all-destination Queue replay (**−2.7%** paired median) and 512-publication Partial full replay (**+1.7%**). The latter's paired increase ranged from **+0.3% to +25.4%**. The larger retry history cost extra capture and replay time on both revisions.

## Evidence

Each host ran **636** primary timing attempts plus **48** separate archive capture attempts. Linux ARM64 ran a further **36** singleton confirmation attempts. The archive also preserves preflights, build identities, original timing and verification files, strict test XML, and the simulation traces. [Archive and restoration](ARCHIVE.md) · [Build and workload provenance](provenance.json)

| Study | Linux ARM64 | macOS ARM64 |
| --- | --- | --- |
| Full fan-out and pressure | [Summary](neo-fanout-summary.json) | [Summary](mac-fanout-summary.json) |
| Paired fan-out | [Summary](neo-fanout-paired-summary.json) · [Singleton confirmation](neo-fanout-singleton-confirmation.json) | [Summary](mac-fanout-paired-summary.json) |
| Direct-send control | [Summary](neo-direct-summary.json) | [Summary](mac-direct-summary.json) |
| Partial acceptance | [Summary](neo-partial-summary.json) | [Summary](mac-partial-summary.json) |
| Process replacement | [Summary](neo-recovery-summary.json) | [Summary](mac-recovery-summary.json) |
| Capture and replay | [Summary](neo-archive-capture-summary.json) | [Summary](mac-archive-capture-summary.json) |
