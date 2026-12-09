# Milestone 6 integration qualification

Framework **0.6.8** integrates the [Milestone 6 Publishing profile](../../../docs/milestones/milestone-6-completion.md). The integration measurement source is `055c4ea7602281168ba25919fc3afa70729aff90`. The control is merged **0.6.7** staging at `921fb99c4f2192f2bf70c302b1e980d36820f0c9`, the merge of Step 6.7. `VERSION` is the sole build input that differs between these sources. The release review expects equivalent performance within each host's measurement variation.

## Correctness

macOS ARM64 (macOS ARM64) and Linux ARM64 (Linux ARM64) each passed **1,204/1,204** CTest cases in fresh Release builds with `-Wall -Wextra -Werror` and diagnostics enabled. Both also ran all eight combinations of all-destination or Partial acceptance, reliable or AllowLoss quotes, and Strict or Fair selection in the [five-process trading simulation](../../../docs/primer.md#22-run-a-five-process-trading-simulation). The coordinator checks actual Audit backpressure, publisher and consumer replacement, exact loss gaps, per-Queue order, audit deduplication, ring reuse and the fixed-log `LogFull` result. Linux ARM64 also reopened the Audit Source and verified `EMPTY` and an unchanged trace.

## Performance method

Both native profiles use fresh diagnostics-off Release builds. Each host runs four normal Publishing workloads with 1 and 2 destinations at 64 payload bytes, and 4 and 8 destinations at 256 payload bytes. A fresh Session, 8,192 drained preload publications, 4,096 warmup publications and 16,384 measured publications are used per attempt. Native fan-out allows eight credits per reliable destination. Each expected destination verifies the message before a logical publication counts as complete. The delivery p99 ends at the last verified destination; processing acknowledgment is timed separately for Required.

The ordinary single-input guard uses public `QueueWriter::send`, one consumer and 64-byte messages with a 64-credit ring. It reports completed messages/s and producer-to-consumer delivery p99. This workload tracks the high-credit tail first isolated in the [Milestone 5 integration qualification](../milestone-5-integration/REPORT.md). The six paired rounds per case compare Required, None and classic nanomsg 1.3.0, with balanced ordering in both native versions and the same nanomsg dependency on both sides. Linux ARM64 uses CPU placement recorded in the attempt manifests. macOS ARM64 uses its normal scheduler. Throughput and p99 in the tables are medians of attempt metrics. A paired change is the median of within-round percent differences. The two version columns identify the adjacent measurement rounds for the unchanged nanomsg comparator.

On both hosts, 43 of 44 Angaria runtime objects are byte-identical between 0.6.7 and 0.6.8. The remaining object, `runtime_session.cpp.o`, carries the framework version. On Linux ARM64 it differs by one byte, the final version digit. All 96 compiled nanomsg objects are byte-identical between the builds on each host.

Each host contributed **216 timed attempts**. The primary series comprises 144 Publishing and 36 direct-send attempts. The independent 36-attempt repeat holds the topology to two destinations and the payload to 64 bytes. Each host also passed the three-mode one-credit Publishing smoke scenario.

## Matched results

In the 64-credit Required direct-send guard, Linux ARM64 completed **427.5k → 429.1k messages/s** and delivery p99 moved **192.26 → 192.36 µs**. The paired changes were **+0.5%** in throughput and **+0.6%** in delivery p99, with individual p99 changes between **−1.5% and +1.6%**. macOS ARM64 completed **882.9k → 893.9k messages/s** and delivery p99 moved **111 → 106.5 µs**. Its paired changes were **−1.0%** in throughput and **−6.4%** in p99, with both directions observed in the six pairs.

In the primary fan-out measurements, paired Required throughput medians ranged from **−2.3% to +0.9%** on Linux ARM64 and **−2.0% to +6.9%** on macOS ARM64. The individual pair ranges crossed zero in every Required fan-out case on both hosts.

[Archived figure · Paired throughput and delivery p99 changes in the primary benchmark runs](../HISTORICAL-FIGURES.md#milestone-6-integration)

Markers show the median paired changes, with bars from the smallest to the largest change observed. The delivery p99 axes use a symmetric logarithmic scale to include the large nanomsg swings on macOS ARM64.

### Two-destination tail repeat

The first 64-byte fan-out block showed higher None delivery p99 on both hosts. The focused repeat preserved all three comparator modes and reversed the first order of revisions. macOS ARM64's p99 median rose again, with three pairs faster and three slower. Linux ARM64's repeat reversed direction. The results leave attribution to the integration revision unresolved. The unchanged macOS ARM64 nanomsg control also varied widely. Its two-destination p99 moved from **53.50 to 1,417.00 µs** across the two primary measurement lanes and from **64.50 to 45.50 µs** in the repeat.

| Host | Series | Staging delivery p99 (µs) | 0.6.8 delivery p99 (µs) | Median paired p99 change | Observed paired p99 change range |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Primary | 28.92 | 34.06 | +14.0% | −5.3% to +72.0% |
| Linux ARM64 | Repeat | 34.98 | 30.72 | −16.7% | −47.5% to +31.5% |
| macOS ARM64 | Primary | 7.50 | 10.00 | +33.0% | −37.5% to +128.6% |
| macOS ARM64 | Repeat | 9.00 | 10.00 | +14.2% | −37.5% to +100.0% |

In the repeat, None verified throughput moved from **532.9k to 587.1k publications/s** on Linux ARM64 (paired **+8.1%**) and from **674.5k to 631.2k publications/s** on macOS ARM64 (paired **−7.8%**). Both hosts had faster and slower pairs. The [Linux ARM64](neo-confirmation-summary.json) and [macOS ARM64](mac-confirmation-summary.json) summaries retain all comparator and acknowledgment results.

## Per-host throughput and latency

The [Linux ARM64](neo-summary.json) and [macOS ARM64](mac-summary.json) summaries also retain the observed ranges and paired changes.

### Linux ARM64 fan-out

| Destinations | Payload (B) | Mode | 0.6.7 verified throughput (k publications/s) | 0.6.8 verified throughput (k publications/s) | 0.6.7 last delivery p99 (µs) | 0.6.8 last delivery p99 (µs) | 0.6.7 last acknowledgment p99 (µs) | 0.6.8 last acknowledgment p99 (µs) |
| ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 64 | Required | 411.9 | 408.3 | 45.94 | 47.16 | 46.90 | 48.80 |
| 1 | 64 | None | 731.1 | 713.6 | 27.32 | 29.32 | — | — |
| 1 | 64 | nanomsg 1.3.0 | 537.5 | 510.9 | 45.10 | 35.98 | — | — |
| 2 | 64 | Required | 367.6 | 363.5 | 51.90 | 48.76 | 52.92 | 49.84 |
| 2 | 64 | None | 555.2 | 524.9 | 28.92 | 34.06 | — | — |
| 2 | 64 | nanomsg 1.3.0 | 270.6 | 263.7 | 25.10 | 25.98 | — | — |
| 4 | 256 | Required | 279.0 | 281.7 | 55.04 | 50.64 | 57.14 | 52.36 |
| 4 | 256 | None | 352.8 | 356.3 | 45.28 | 31.94 | — | — |
| 4 | 256 | nanomsg 1.3.0 | 119.4 | 118.6 | 32.92 | 31.14 | — | — |
| 8 | 256 | Required | 251.1 | 248.4 | 61.46 | 60.42 | 64.22 | 63.98 |
| 8 | 256 | None | 267.0 | 263.0 | 46.74 | 48.42 | — | — |
| 8 | 256 | nanomsg 1.3.0 | 32.6 | 32.6 | 54.12 | 52.42 | — | — |

### Linux ARM64 direct 64-byte, 64-credit singleton

| Mode | 0.6.7 completed throughput (k messages/s) | 0.6.8 completed throughput (k messages/s) | 0.6.7 delivery p99 (µs) | 0.6.8 delivery p99 (µs) | 0.6.7 acknowledgment p99 (µs) | 0.6.8 acknowledgment p99 (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Required | 427.5 | 429.1 | 192.26 | 192.36 | 193.14 | 193.22 |
| None | 723.6 | 729.0 | 11.02 | 12.72 | — | — |
| nanomsg 1.3.0 | 557.0 | 553.3 | 16.98 | 15.66 | — | — |

### macOS ARM64 fan-out

| Destinations | Payload (B) | Mode | 0.6.7 verified throughput (k publications/s) | 0.6.8 verified throughput (k publications/s) | 0.6.7 last delivery p99 (µs) | 0.6.8 last delivery p99 (µs) | 0.6.7 last acknowledgment p99 (µs) | 0.6.8 last acknowledgment p99 (µs) |
| ---: | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 64 | Required | 662.9 | 698.8 | 10.50 | 11.50 | 10.50 | 11.50 |
| 1 | 64 | None | 722.3 | 737.4 | 6.00 | 5.00 | — | — |
| 1 | 64 | nanomsg 1.3.0 | 691.1 | 742.3 | 41.00 | 32.50 | — | — |
| 2 | 64 | Required | 535.1 | 554.8 | 14.50 | 15.00 | 14.50 | 15.50 |
| 2 | 64 | None | 665.7 | 682.6 | 7.50 | 10.00 | — | — |
| 2 | 64 | nanomsg 1.3.0 | 448.5 | 460.7 | 53.50 | 1417.00 | — | — |
| 4 | 256 | Required | 395.7 | 391.7 | 49.50 | 45.50 | 50.50 | 46.50 |
| 4 | 256 | None | 425.6 | 425.5 | 23.50 | 24.50 | — | — |
| 4 | 256 | nanomsg 1.3.0 | 193.1 | 200.8 | 63.00 | 56.50 | — | — |
| 8 | 256 | Required | 320.1 | 310.9 | 59.00 | 55.50 | 59.50 | 57.50 |
| 8 | 256 | None | 328.5 | 328.0 | 31.00 | 29.50 | — | — |
| 8 | 256 | nanomsg 1.3.0 | 102.9 | 102.6 | 104.00 | 119.00 | — | — |

### macOS ARM64 direct 64-byte, 64-credit singleton

| Mode | 0.6.7 completed throughput (k messages/s) | 0.6.8 completed throughput (k messages/s) | 0.6.7 delivery p99 (µs) | 0.6.8 delivery p99 (µs) | 0.6.7 acknowledgment p99 (µs) | 0.6.8 acknowledgment p99 (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Required | 882.9 | 893.9 | 111.00 | 106.50 | 111.50 | 106.50 |
| None | 1236.4 | 1230.5 | 35.00 | 38.50 | — | — |
| nanomsg 1.3.0 | 825.9 | 799.6 | 17.00 | 17.50 | — | — |

## Step 6.7 coverage and open performance costs

The [full Step 6.7 study](../milestone-6-final-qualification/REPORT.md) contains the 1/2/4/8-destination matrix at all three payload sizes, backpressure, Partial acceptance and retry, recovery, and public archive capture. The integration repeats the ordinary workload controls on the new build and uses the full study for the other profiles. On Linux ARM64, the 4-destination Required, 256-byte Step 6.7 case verified **279.2k publications/s** with a **55.2 µs** last-delivery p99. Its matched nanomsg control verified **118.2k publications/s** with a **31.2 µs** p99. In the 4,096-history Partial retry recovery case at 256 bytes, Linux ARM64's median verified catch-up throughput fell from **110.5k** uninterrupted to **68.0k publications/s** after replacing the producer, a **38.6%** paired decrease. That recovery cost was present in 0.6.6 and 0.6.7.

The [archive guide](ARCHIVE.md) identifies the raw integration inputs and strict reconstruction commands.
