# Step 6.4 partial Publishing qualification

Framework **0.6.4** accepts eligible destinations of a partial Publishing set even when a peer is full. One producer-log record retains the payload and the complete ordered outcome when any destination accepts. A wholly rejected attempt consumes no record. Both publication status overloads and an identical repeat return the original outcomes, including rejected destinations. Queue-filtered replay selects records accepted by that Queue and returns the complete snapshot. The measured revision is `31b77ae2804b8c825a8ee56c2b2701953f622c45`. The 0.6.3 controls use `ff95254`, whose compiled and test input objects match the merged staging baseline `5b7aa45`.

macOS ARM64 and Linux ARM64 each passed **1,169/1,169** strict Release tests with diagnostics enabled. Tests cover mixed and all-rejected credit, independent Queue sequences and byte/count quotas, inherited and explicit TOML policy, an AllowLoss destination, producer replacement, and replay filtered by a rejected Queue. The primer runs the same application with both policies.

## Workloads and expected costs

The **Partial** cohort compares the same policy across four cases with four configured destinations and 256-byte payloads. Required and None acknowledgment run separately. Each case and mode has six attempts of 12,288 logical publications. The warmup uses one publication to fill any held one-credit Queues before the measured interval. The remaining Queues have capacity for the whole finite burst. Complete acceptance verifies four deliveries per committed publication. Each mixed case verifies three. The mixed AllowLoss case includes one eligible loss-enabled destination with room for the burst. All-rejected runs verify zero deliveries and zero measured log growth. The full ordered snapshot still occupies four rows whenever a publication commits.

The **all-destination IPC control** compares 0.6.3 with 0.6.4 on the same host. One producer and 1, 2, 4 or 8 independently placed consumers exchange 256-byte payloads. Each attempt preloads 8,192 publications, warms up 4,096, and measures 16,384 with eight native credits per Queue. Native Required, native None and classic nanomsg 1.3.0 use all six profile orders. Revision order alternates within each paired cell. The [Step 6.3 full matrix](../milestone-6-public-publishing/REPORT.md) retains the three-payload baseline.

The **direct control** compares the two revisions in process across 12 pairs. It tests established direct cycles and reopening at 64, 192 and 4,160 retained records. Ordinary Release timings use diagnostics off. Linux ARM64 pins the producer and each IPC consumer to distinct cores beginning at CPU 2 and runs the direct control on CPU 2. macOS ARM64 uses ordinary scheduling.

A complete or mixed commit writes one payload, all outcome rows and one committed tail. A mixed commit can verify fewer deliveries and acknowledgments because fewer destinations accept. Compare those workloads within the same policy and acknowledgment mode. The unchanged all-destination IPC and direct workloads check for changes in existing costs.

## Direct controls

Each host reconstructed 48 direct benchmark invocations. Across 132 public direct-cycle cells, the median of the cell-level paired timing changes was **−0.16% on Linux ARM64** and **−1.64% on macOS ARM64**. Observed revision ranges overlap in every public cell. The following table tracks the 192-record reopen case that regressed in Step 6.2 and improved in Step 6.3.

| Host | Endpoint | 0.6.3 reopen median (µs) | 0.6.4 reopen median (µs) | Median paired latency change (%) |
| --- | --- | ---: | ---: | ---: |
| Linux ARM64 | Consumer | 120.94 | 122.00 | +0.79 |
| Linux ARM64 | Producer | 96.06 | 97.00 | +0.69 |
| macOS ARM64 | Consumer | 157.60 | 158.06 | +1.00 |
| macOS ARM64 | Producer | 132.44 | 132.27 | −0.85 |

Across all three reopen histories the paired medians range from −0.48% to +1.70% on Linux ARM64 and from −4.00% to +1.00% on macOS ARM64. [Linux ARM64 direct controls](neo-direct-summary.json) · [macOS ARM64 direct controls](mac-direct-summary.json)

## Partial Publishing results

Throughput counts publications whose entire accepted subset verified delivery. Delivery p99 starts at the logical attempt and ends when the last accepted destination receives the message. Acknowledgment p99 ends when the last accepted route has been acknowledged. Timing entries are medians of six runs. Counts are per run and match across hosts.

[Archived figure · Verified Partial throughput and last accepted delivery p99, with observed ranges](../HISTORICAL-FIGURES.md#milestone-6-partial-publishing)

| Credit case | Ack mode | Fully accepted IDs | Partially accepted IDs | Fully rejected IDs | Accepted routes | Rejected routes | Verified deliveries | Acknowledged routes | Skipped routes |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| All eligible | Required | 12,288 | 0 | 0 | 49,152 | 0 | 49,152 | 49,152 | 0 |
| All eligible | None | 12,288 | 0 | 0 | 49,152 | 0 | 49,152 | 0 | 0 |
| One full | Required | 0 | 12,288 | 0 | 36,864 | 12,288 | 36,864 | 36,864 | 0 |
| One full | None | 0 | 12,288 | 0 | 36,864 | 12,288 | 36,864 | 0 | 0 |
| One full + AllowLoss | Required | 0 | 12,288 | 0 | 36,864 | 12,288 | 36,864 | 36,864 | 0 |
| One full + AllowLoss | None | 0 | 12,288 | 0 | 36,864 | 12,288 | 36,864 | 0 | 0 |
| All full | Required | 0 | 0 | 12,288 | 0 | 49,152 | 0 | 0 | 0 |
| All full | None | 0 | 0 | 12,288 | 0 | 49,152 | 0 | 0 | 0 |

| Host | Credit case | Ack mode | Logical attempts (k attempts/s) | Verified throughput (k pub/s) | Last accepted delivery p99 (µs) | Last acknowledgment p99 (µs) | Publish call p99 (µs) |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | All eligible | Required | 360.9 | 247.0 | 14,556.0 | 14,557.3 | 7.5 |
| Linux ARM64 | All eligible | None | 328.5 | 328.5 | 3,715.8 | — | 8.4 |
| Linux ARM64 | One full | Required | 367.2 | 247.7 | 14,775.9 | 14,777.3 | 6.5 |
| Linux ARM64 | One full | None | 364.4 | 349.0 | 3,680.1 | — | 6.6 |
| Linux ARM64 | One full + AllowLoss | Required | 382.0 | 222.0 | 22,275.1 | 22,276.5 | 5.6 |
| Linux ARM64 | One full + AllowLoss | None | 375.1 | 296.8 | 9,871.6 | — | 5.7 |
| Linux ARM64 | All full | Required | 559.0 | — | — | — | 1.0 |
| Linux ARM64 | All full | None | 566.3 | — | — | — | 0.9 |
| macOS ARM64 | All eligible | Required | 510.5 | 448.0 | 4,912.5 | 4,913.5 | 5.5 |
| macOS ARM64 | All eligible | None | 458.2 | 458.1 | 69.0 | — | 3.0 |
| macOS ARM64 | One full | Required | 502.7 | 452.9 | 2,655.0 | 2,655.0 | 4.5 |
| macOS ARM64 | One full | None | 429.7 | 429.6 | 63.0 | — | 3.0 |
| macOS ARM64 | One full + AllowLoss | Required | 450.5 | 381.9 | 4,772.5 | 4,773.5 | 3.0 |
| macOS ARM64 | One full + AllowLoss | None | 438.9 | 437.3 | 308.5 | — | 2.0 |
| macOS ARM64 | All full | Required | 669.5 | — | — | — | 1.0 |
| macOS ARM64 | All full | None | 920.7 | — | — | — | 1.0 |

On Linux ARM64, with one full Queue versus all eligible, Required throughput was +0.3% and its last accepted delivery p99 was +1.5%. None throughput was +6.2% and its last accepted delivery p99 was -1.0%.

On macOS ARM64, with one full Queue versus all eligible, Required throughput was +1.1% and its last accepted delivery p99 was -46.0%. None throughput was -6.2% and its last accepted delivery p99 was -8.7%.

On Linux ARM64, adding an AllowLoss destination to the mixed case increased delivery p99 to **22.28 ms** in Required and **9.87 ms** in None. The AllowLoss destination had the highest per-destination p99 in both modes. No route was skipped in this burst-sized configuration. Every committing run added **6,291,456 bytes**, including its rejected rows. All-full cases appended zero bytes.

## Same-host revision controls

Both revisions use the same all-destination workload and nanomsg comparator. Per-revision values are medians of six runs. Paired changes are medians of the six within-pair percentage changes. Positive rate changes mean greater throughput. Positive p99 changes mean longer latency.

### Linux ARM64

| Destinations | Profile | Baseline throughput (k pub/s) | Candidate throughput (k pub/s) | Paired throughput change (%) | Baseline delivery p99 (µs) | Candidate delivery p99 (µs) | Paired p99 change (%) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | Required | 335.5 | 311.7 | -7.3 | 52.0 | 53.8 | +5.6 |
| 1 | None | 495.3 | 481.8 | -2.6 | 29.2 | 30.1 | +18.4 |
| 1 | nanomsg | 411.5 | 406.7 | -1.1 | 52.0 | 24.4 | -26.1 |
| 2 | Required | 303.6 | 290.5 | -3.4 | 50.5 | 54.8 | +9.6 |
| 2 | None | 407.5 | 414.1 | +0.7 | 37.4 | 38.6 | -4.4 |
| 2 | nanomsg | 234.0 | 230.1 | -2.2 | 27.9 | 33.4 | +23.9 |
| 4 | Required | 284.8 | 279.8 | -1.9 | 49.8 | 50.5 | +2.9 |
| 4 | None | 346.1 | 354.8 | +1.8 | 29.5 | 40.2 | +38.4 |
| 4 | nanomsg | 119.8 | 118.5 | -1.4 | 34.9 | 34.7 | -0.0 |
| 8 | Required | 247.2 | 251.0 | +0.1 | 63.7 | 59.6 | +2.1 |
| 8 | None | 261.7 | 269.0 | +2.3 | 40.6 | 47.1 | +16.9 |
| 8 | nanomsg | 32.4 | 32.2 | -0.9 | 53.9 | 54.5 | +2.0 |

### macOS ARM64

| Destinations | Profile | Baseline throughput (k pub/s) | Candidate throughput (k pub/s) | Paired throughput change (%) | Baseline delivery p99 (µs) | Candidate delivery p99 (µs) | Paired p99 change (%) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | Required | 458.8 | 534.9 | +16.9 | 16.0 | 23.5 | +6.7 |
| 1 | None | 552.0 | 591.0 | +8.4 | 9.0 | 9.0 | -5.6 |
| 1 | nanomsg | 550.6 | 561.1 | +2.5 | 18.0 | 17.0 | +3.1 |
| 2 | Required | 449.8 | 434.9 | -2.3 | 30.0 | 18.0 | -26.9 |
| 2 | None | 535.8 | 518.0 | -2.9 | 9.5 | 11.5 | +22.2 |
| 2 | nanomsg | 379.1 | 369.3 | -2.5 | 44.0 | 47.0 | -26.2 |
| 4 | Required | 403.7 | 406.4 | +0.8 | 37.0 | 36.0 | -1.2 |
| 4 | None | 454.1 | 460.8 | +2.9 | 22.5 | 18.5 | -9.2 |
| 4 | nanomsg | 213.0 | 218.2 | +1.6 | 42.0 | 40.5 | -2.5 |
| 8 | Required | 330.2 | 337.1 | +3.0 | 44.0 | 51.0 | +18.5 |
| 8 | None | 334.8 | 351.5 | +6.2 | 21.0 | 21.5 | +0.3 |
| 8 | nanomsg | 108.2 | 103.4 | -3.1 | 81.5 | 76.5 | -6.2 |

### Focused confirmations

The two initial macOS ARM64 delivery p99 increases did not repeat. Two-destination None changed from **+22.2%** in the main cohort to **0.0%** in the follow-up. Eight-destination Required changed from **+18.5%** to **−17.7%**.

Linux ARM64's one-destination Required throughput drop was smaller in the follow-up, with pairs in both directions. At two destinations, the lower throughput repeated.

| Linux ARM64 Required destinations | Initial paired throughput change (%) | Follow-up 0.6.3 throughput (k pub/s) | Follow-up 0.6.4 throughput (k pub/s) | Follow-up paired throughput change (%) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | −7.34 | 336.43 | 326.97 | −2.49 |
| 2 | −3.42 | 305.84 | 290.10 | −5.40 |

For two-destination Required on Linux ARM64, median producer retries increased from **20,954 to 24,358** in the main cohort and from **21,392 to 23,858** in the follow-up. Successful publish API p50 moved from **940 to 920 ns** and **960 to 920 ns**, respectively. The measurements associate lower verified throughput with more credit retries and later deliveries.

A third Linux ARM64 cohort held the **0.6.3 benchmark worker source** constant across revisions. The diagnostic recompiled only the worker and linked the byte-identical **0.6.4 runtime library**. Two-destination Required verified throughput was **299.91k pub/s** on 0.6.3 and **302.26k pub/s** in the diagnostic, with a median paired change of **+0.04%** and changes in both directions. Median paired delivery p99 changed **−1.57%**. The repeatable rate difference in the main and follow-up cohorts was sensitive to the benchmark worker and run conditions. This control leaves the specific source of that sensitivity unresolved. [Fixed-worker diagnostic](neo-common-worker-summary.json)

## Evidence

Each host completed **144 paired all-destination IPC attempts, 48 Partial attempts, 48 direct invocations and 72 focused IPC confirmation attempts**. Linux ARM64 also completed **36 fixed-worker diagnostic attempts**. Raw reconstruction checks all retained populations, counters, ordered delivery, payloads, producer-log growth and source/build identities. The report and figure use the verified summaries. [benchmark archive and restoration](ARCHIVE.md) · [Build provenance](provenance.json)

[Linux ARM64 Partial](neo-partial-summary.json) · [macOS ARM64 Partial](mac-partial-summary.json) · [Linux ARM64 paired IPC](neo-all-destination-summary.json) · [macOS ARM64 paired IPC](mac-all-destination-summary.json) · [Linux ARM64 confirmation](neo-confirmation-summary.json) · [macOS ARM64 confirmation](mac-confirmation-summary.json)
