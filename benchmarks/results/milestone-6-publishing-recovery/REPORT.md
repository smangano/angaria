# Step 6.6 Publishing recovery qualification

Framework **0.6.6** qualifies Publishing on a running host when a process is interrupted. The measured and strictly tested source is `d312282ed3b225007e1d8f75de5213811a2a901e`. The baseline is the 0.6.5 runtime at `27fdb9f1c5c7e669c99016e19aaccbd4f7946255`, which matches the runtime at the Step 6.5 staging merge. macOS ARM64 and Linux ARM64 each passed **1,202/1,202** strict Release tests with diagnostics enabled.

## Process interruption and record validation

An independent executable uses the production producer log and Publishing paths. A private observer stops it at a provisional write, at the complete record before the tail store, after the tail store, before hints, before the first hint's stamp, or after the first hint. The parent kills the child without cleanup and verifies what a live Source and replacement producer observe. The pipe carries only readiness and status.

- **Initial publication and retained retry.** Eighteen tests stop all-destination and partial publication, or a retry of an older ID. Before the tail store no new route is visible. After it, every newly accepted route can deliver with the correct bytes, identity, publication time and sequence, independently of the descriptor hints. Repeated interrupted replacement retains the committed outcome. A repeated retry uses no extra credit.
- **Live pause and independent progress.** Two tests let Required and None consumers receive while the publisher is paused on its first hint. Returned credit suppresses redundant late hints on the other reliable Queue. Subsequent sends wrap the one-slot rings, an independent producer completes work while the original is paused, and a delayed loss-enabled Source reports the exact gap before resuming.
- **Malformed committed records.** Eight tests deliberately change record framing, snapshot identity or route ordering, or the reference to the original retry payload. The affected Source, cold writer and fresh archive reject the invalid committed prefix. An earlier frozen archive cut still returns the outcome it captured.

The private observer exercises the same commit, routing and hint code as ordinary endpoints. This evidence covers process death and a paused writer on the same coherent host.

## Matched native recovery workload

Each trial drains a history of **512 or 4,096 logical publications**, queues **128 logical publications**, and either retains the live writer or kills it with SIGKILL and starts an independent replacement. This timing interruption occurs after the backlog is prepared. The correctness suite above separately covers the individual commit and descriptor boundaries.

The all-destination profile leaves both routes queued. The Partial retry profile first fills one route with a separate message, so the delayed route is rejected. When a consumer returns credit, the continuing or replacement publisher retries the retained publication. The worker verifies both deliveries, Required acknowledgments, original identity, payload, sequence, and matching physical log populations. The retry profile has additional filler work and retry records. Each profile's modes are matched within that profile.

Each host ran **192** main attempts, balanced across six rounds, two payload sizes (**64 and 256 bytes**), two histories, two profiles, and both recovery modes on both revisions. The replacement transition starts before kill and reap and ends when the replacement reports the retained publication status. Writer reopen measures Task attachment and Publishing endpoint open inside that transition. Verified catch-up throughput starts after writer readiness. Last-delivery p99 below starts at the beginning of catch-up and ends when both destinations have verified delivery. The raw summary separately includes p99 from the transition and through acknowledgment.

The expected cost of replacement is a longer transition and validated writer reopen, with similar delivery once the writer is ready. The existing all-destination control checks ordinary publication separately.

### Replacement transition at 256 bytes

| Host | Profile | Drained history (pub) | Uninterrupted readiness (µs) | Replacement readiness (ms) | Median writer reopen (ms) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | All destinations | 512 | 30.1 | 4.150 | 1.125 |
| Linux ARM64 | All destinations | 4,096 | 27.9 | 7.449 | 4.560 |
| Linux ARM64 | Partial retry | 512 | 38.6 | 6.072 | 2.461 |
| Linux ARM64 | Partial retry | 4,096 | 18.6 | 9.870 | 6.875 |
| macOS ARM64 | All destinations | 512 | 15.5 | 4.056 | 0.650 |
| macOS ARM64 | All destinations | 4,096 | 12.0 | 4.895 | 1.446 |
| macOS ARM64 | Partial retry | 512 | 10.0 | 4.120 | 0.868 |
| macOS ARM64 | Partial retry | 4,096 | 11.0 | 6.553 | 2.992 |

### Catch-up after writer readiness at 256 bytes and 4,096 prior publications

| Host | Profile | Uninterrupted throughput (k pub/s) | Replacement throughput (k pub/s) | Uninterrupted last-delivery p99 (µs) | Replacement last-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | All destinations | 197.3 | 189.3 | 635.2 | 666.2 |
| Linux ARM64 | Partial retry | 108.7 | 50.2 | 1166.3 | 2554.3 |
| macOS ARM64 | All destinations | 651.4 | 648.1 | 193.5 | 194.5 |
| macOS ARM64 | Partial retry | 337.7 | 325.8 | 376.0 | 390.0 |

[Archived figure · Writer reopen and completed catch-up rates at 256 bytes](../HISTORICAL-FIGURES.md#milestone-6-publishing-recovery)

At reopening in the 4,096-history cases, all-destination has **4,224 physical records**. Partial has **12,544 physical records**, including the drained history's retries and the 128 pending items' fillers and initial publications. Acknowledged catch-up through both routes on macOS ARM64 was within about 4% of the uninterrupted median at the larger 256-byte history. On Linux ARM64, all-destination catch-up was close to the uninterrupted primary cohort. The large Partial recovery continued to drain more slowly even after the writer reported ready.

In Linux ARM64's primary large 256-byte Partial cohort, **0.6.5** catch-up fell from **100.8 to 55.9 k pub/s** after replacement, with last-delivery p99 increasing from **1,265.2 to 2,269.4 µs**. In **0.6.6**, it fell from **108.7 to 50.2 k pub/s** and p99 increased from **1,166.3 to 2,554.3 µs**. Across the primary replacement lanes, the paired 0.6.5-to-0.6.6 throughput change for that case was **−9.8%**, with individual pairs ranging from **−27.8% to +38.0%**. The replacement penalty already exists in the baseline workload.

The primary 0.6.6 Partial median from catch-up start to the first verified publication rose from **528.6 to 1,065.1 µs**. The remaining 127 deliveries took **645.3 to 1,505.9 µs** from the first verified publication to the last. The first interval includes returning all held filler credits and waiting for the first retry. Both intervals also grew on 0.6.5.

The independent 48-attempt Linux ARM64 confirmation repeated the **49.0% paired Partial throughput loss** after replacement on 0.6.6. Last-delivery p99 was **1,152.5 µs uninterrupted** and **2,272.0 µs after replacement**, a **96.3% paired increase**. The 0.6.5 control again slowed after replacement, from **108.0 to 48.9 k pub/s**. In the replacement-only comparison across versions, the paired throughput change reversed from **−9.8%** in the primary cohort to **+4.6%** in confirmation. The repeatable finding is the cost of replacement for this workload on Linux ARM64. The all-destination replacement throughput changes were **−3.0%** in the primary cohort and **−7.3%** in confirmation versus uninterrupted operation.

[Linux ARM64 recovery](neo-recovery-summary.json) · [macOS ARM64 recovery](mac-recovery-summary.json) · [Linux ARM64 recovery confirmation](neo-recovery-confirmation.json)

## Independent-process fan-out control

Each host ran 72 matched ordinary-path attempts using an identical benchmark worker, **64-byte payloads**, one or two consumer processes, and an 8,192-publication preload plus 4,096 warmup and 16,384 measured publications. The native profiles use eight credits per Queue. Nanomsg 1.3.0 is the unchanged IPC comparator. Each verified publication delivered to every destination. The table uses run medians. The paired changes below use the median of within-round changes.

| Host | 64 B two-destination profile | 0.6.5 throughput (k pub/s) | 0.6.6 throughput (k pub/s) | 0.6.5 last-delivery p99 (µs) | 0.6.6 last-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Required | 375.4 | 361.3 | 51.08 | 48.58 |
| Linux ARM64 | None | 532.1 | 565.3 | 35.58 | 30.96 |
| Linux ARM64 | nanomsg 1.3.0 | 267.8 | 263.2 | 32.36 | 30.48 |
| macOS ARM64 | Required | 537.3 | 534.9 | 12.50 | 16.50 |
| macOS ARM64 | None | 627.4 | 634.8 | 8.50 | 8.00 |
| macOS ARM64 | nanomsg 1.3.0 | 425.9 | 416.5 | 40.00 | 43.00 |

Two-destination Required had lower paired-median throughput in all three cohorts, **−3.4% on Linux ARM64**, **−0.8% on macOS ARM64**, and **−4.7% in the macOS ARM64 confirmation**. Each cohort included at least one faster candidate pair. Its paired last-delivery p99 changed **+2.9%**, **+4.5%**, and **+6.9%**, respectively, with increases and decreases within each cohort. The macOS ARM64 confirmation reversed the primary one-destination Required p99 decrease and moved the primary two-destination None decrease to zero. The unchanged nanomsg comparator also had variable tails, including **+20.5%** paired p99 in the two-destination macOS ARM64 confirmation.

[Linux ARM64 fan-out](neo-fanout-summary.json) · [macOS ARM64 fan-out](mac-fanout-summary.json) · [macOS ARM64 fan-out confirmation](mac-fanout-confirmation.json)

## Evidence

The raw archive includes the strict test XML, release build provenance, smoke tests, main and confirmation timings, and the initial Linux ARM64 build attempt that exposed a test generator portability issue. [Restoration and verification](ARCHIVE.md) · [Source and build provenance](provenance.json)
