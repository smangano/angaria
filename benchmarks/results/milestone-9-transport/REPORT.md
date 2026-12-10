# Common message-path optimization after Milestone 9

The Linux ARM64 measurements reproduce the recorded-message regressions seen in Milestone 8. Two effects stand out. With acknowledgment disabled, messages wait longer between send return and delivery at a 64-credit Queue. With acknowledgment required, both worker processes spend more CPU per completed message and throughput falls. The final Milestone 9 comparison against 0.8.7 found fixed-message throughput stable within 1% on Linux ARM64. Generic mixed-length bytes declined 2.4% by paired median in that comparison. [Milestone 8 final qualification](../milestone-8-final-qualification/REPORT.md#linux-arm64-direct-ipc-regressions) · [Milestone 9 final qualification](../milestone-9-final-qualification/REPORT.md#fixed-binary-delivery)

## Reproducing the historical regression

Linux ARM64 ran six matched pairs per profile for both unpaced traffic and a schedule of 500,000 offers/s, with 64-byte recorded publications and 64 Queue credits. A Queue credit permits one more outstanding message. Each attempt verified 16,384 measured deliveries after 8,192 prefill and 4,096 warm-up messages. Both revisions used the same IPC worker source on CPUs 2 and 3. The baseline was 0.6.8 at `055c4ea7602281168ba25919fc3afa70729aff90`. The 0.9.7 build at `137dba6d19581914d68a393be6e0cfe843733966` has the same runtime, headers and benchmark worker as the merged staging tip `5651682dd98d4b13797cf86a75258e313d473a0a`. [Paired results](summaries/neo-history.json) · [Latency split](summaries/neo-history-tails.json)

| Unpaced profile | Completed throughput (k messages/s), 0.6.8 → 0.9.7 | Paired throughput change | Offer-to-delivery p99 (µs), 0.6.8 → 0.9.7 | Paired p99 change |
| --- | ---: | ---: | ---: | ---: |
| Angaria None | 724.03 → 726.17 | −0.4% | 21.70 → 100.40 | +366.7% |
| Angaria Required | 427.92 → 395.33 | −7.5% | 197.34 → 208.38 | +6.2% |

The absolute numbers are cohort medians. Percentage changes are medians of the individual paired ratios. Delivery is the return from receive. With acknowledgment required, offer-to-acknowledgment p99 rose from 198.20 to 209.28 µs. The nanomsg control changed −0.6% in completed throughput by paired median.

For None, the separate p99 from offer to successful send return was 3.08 → 3.24 µs. From send return to receive return it was 19.84 → 98.96 µs. The number of later sends that had already returned successfully at delivery rose from 14 to 63 at p99. This count is a lower bound on later committed messages, since some sends can still be in progress. The split includes Queue residence, scheduling, and receive work. Each interval has its own distribution. At 500,000 offers/s, None offer-to-delivery p99 again rose, from 13.86 to 90.72 µs. Required was capacity-limited at that offer rate.

![Linux ARM64 historical throughput and latency](neo-history.svg)

For Required, the later-send count stayed at 63 at p99 while active CPU per verified publication rose from about 2.33 to 2.52 µs in each process. Linux ARM64 `perf` separately sampled userspace cycles in the producer on CPU 2 and the consumer on CPU 3. Two alternating trials per revision and profile used 131,072 measured publications each. Estimated Required producer cycles per publication rose 7.5% and consumer cycles 8.4%. In the None lane they moved −1.4% and +2.6%, respectively. Depending on the lane and role, up to 35% of sampled cycles lacked a resolved symbol. The profiles show extra work on both sides and motivate controlled changes. [Cycle samples by symbol](summaries/neo-perf.json)

## Finding the Milestone 8 boundary

The adjacent releases use the same worker source, workload, 64-credit limit and Linux ARM64 CPU placement as the unpaced history runs. Each comparison uses six pairs and covers the fixed recorded layout. These runs measure the shared path when disk-limited logging is available in the runtime.

| Revision boundary | None completed throughput change | None delivery p99 change | Required completed throughput change | Required delivery p99 change | nanomsg completed throughput change |
| --- | ---: | ---: | ---: | ---: | ---: |
| 0.8.2 → 0.8.3 | +1.26% | +0.74% | +1.48% | −1.31% | +1.82% |
| 0.8.3 → 0.8.4 | −1.96% | +14.58% | −4.18% | +4.15% | −1.14% |
| 0.8.4 → 0.8.5 | −1.62% | +2.15% | −0.30% | +0.18% | −2.07% |

All six Required pairs lost throughput at 0.8.4. That step introduced disk-limited producer logs and changed helpers used by fixed logs too. It moved index lookup to helpers that select the index layout and return entries by value, and gave the public record view a handle that keeps mapped segments alive while their bytes are borrowed. The adjacent-version comparison locates the loss at the 0.8.4 change set. Measuring the index and record-view costs individually requires separate runtime trials. The Source ownership optimization is independent of this storage change. [0.8.2 to 0.8.3](summaries/8-2-to-8-3.json) · [0.8.3 to 0.8.4](summaries/8-3-to-8-4.json) · [0.8.4 to 0.8.5](summaries/8-4-to-8-5.json)

## Isolated runtime trials

Every row compares an independent code change with the same 0.9.7 build and 64-byte/64-credit workload. Positive throughput and negative latency changes are improvements. Six pairs per profile included the same nanomsg 1.3.0 control. macOS ARM64 used its native scheduler, with process and system snapshots before and after each group. Background Codex workers and macOS media analysis were active during some groups.

| Host | Candidate | None completed throughput change | None delivery p99 change | Required completed throughput change | Required delivery p99 change | nanomsg completed throughput change |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | Combined direct-send log preflight | +0.01% | +9.44% | −0.34% | −0.50% | −2.55% |
| Linux ARM64 | Source ownership check under operation slot | +0.09% | −52.76% | +5.27% | −3.93% | +0.22% |
| Linux ARM64 | Inline atomic load/store | −1.14% | +1.62% | +2.10% | −1.53% | +2.08% |
| macOS ARM64 | Combined direct-send log preflight | +0.38% | +9.24% | −2.74% | −15.31% | −7.39% |
| macOS ARM64 | Source ownership check under operation slot | +1.31% | −20.29% | +0.65% | −2.90% | −12.56% |
| macOS ARM64 | Inline atomic load/store | −7.07% | −4.19% | +1.79% | −1.05% | −0.47% |

Combined send preflight reused the original-ID lookup and eligibility checks before checking Queue credit. On Linux ARM64, None delivery p99 increased in every pair and Required throughput was essentially flat. Inlining the existing acquire and release atomic operations lost None throughput in every Linux ARM64 pair. Its 2.10% Required gain was comparable to nanomsg control movement and came with a 7.07% macOS ARM64 None throughput loss. [Individual attempt summaries](summaries/)

The Source change covers ordinary receive, acknowledge, and release, independently of the payload codec. The normal path checks the Source's cached process and Thread affinity before touching the operation slot. It validates the live Task by reference while holding the same slot that serializes Source close. The slot prevents close from clearing the retained Task during the check or operation. The existing ownership check still validates the Task and its retained parent claim. The old cold path diagnoses invalid and foreign handles. This removes an atomic shared Task handle copy from each consumer operation. In the first Linux ARM64 trial, the Required throughput gain ranged from 4.7% to 6.7% across all six pairs. None delivery p99 fell in all six.

## Source optimization confirmation

The fixed repeat uses the original public ordinary-send worker and workload. The mixed guard uses the same mixed-payload worker source for both builds, cycles through 64, 129, 511, and 1,024 bytes, and verifies exact payload hashes, ordering, and the acknowledgment for Required. Each lane uses 64 credits, 512 warm-up messages, and 8,192 measured messages. Each row reflects six pairs. Mixed tests pinned the two Linux ARM64 workers separately to CPUs 2 and 3.

| Host | Workload | Profile | Paired completed throughput change | Paired delivery p99 change |
| --- | --- | --- | ---: | ---: |
| Linux ARM64 | Fixed repeat | None | −1.65% | −67.43% |
| Linux ARM64 | Fixed repeat | Required | +4.67% | −2.77% |
| Linux ARM64 | Mixed bytes | None | +0.18% | −11.96% |
| Linux ARM64 | Mixed bytes | Required | +5.31% | −6.30% |
| macOS ARM64 | Fixed repeat | None | +4.42% | +38.72% |
| macOS ARM64 | Fixed repeat | Required | −2.23% | −28.19% |
| macOS ARM64 | Mixed bytes | None | +4.00% | +4.78% |
| macOS ARM64 | Mixed bytes | Required | −2.88% | +12.87% |

In the Linux ARM64 fixed repeat, Required throughput went from 396.27 to 415.55 k messages/s and None delivery p99 went from 93.44 to 29.72 µs. Required fixed throughput increased in all twelve pairs across the original trial and repeat. None fixed delivery p99 fell in all twelve. The repeat also showed a small consistent None throughput cost, with all six pairs down. Linux ARM64 mixed Required completion p99, measured through acknowledgment, fell 6.09%.

macOS ARM64 fixed results varied across the two groups. For None, delivery p99 changed −20.29% in the original and +38.72% in the repeat. The corresponding nanomsg control changed +53.12% and +42.17%. macOS ARM64 mixed Required had a −2.88% throughput point estimate, with the six pair changes ranging from −33.25% to +75.74%. The macOS ARM64 evidence confirms functional support and leaves the timing effect unresolved.

![Linux ARM64 Source ownership check throughput and delivery p99](neo-source-operation.svg)

The repeatable Linux ARM64 Required throughput and None latency gains justify keeping the Source change for review, including the measured fixed None throughput cost. The diagnostics-enabled Release builds used `-Wall -Wextra -Werror`. macOS ARM64 passed 1,337 tests and Linux ARM64 passed 1,352. Each skipped the opt-in disk-exhaustion test. The Source-only build hash is `49ac76fa9b57fe9acc6f6c09a2254279e747b6c7`. [Linux ARM64 fixed](summaries/neo-source-confirm-fixed.json) · [Linux ARM64 mixed](summaries/neo-source-confirm-mixed.json) · [macOS ARM64 fixed](summaries/mac-source-confirm-fixed.json) · [macOS ARM64 mixed](summaries/mac-source-confirm-mixed.json)

## Queue credits and latency

A separate Linux ARM64 sweep changed only the Queue credit count on unmodified 0.9.7. The 250k lane schedules one offer every 4 µs, below the measured capacity in both modes. Delivery p99 starts when the producer begins the logical send. Scheduled-to-delivery p99 also includes delays before the producer starts the send. [Six rounds per setting](summaries/neo-credit.json)

| Offered schedule | Profile | Completed throughput (k messages/s), 64 → 8 credits | Offer-to-delivery p99 (µs), 64 → 8 credits | Scheduled-to-delivery p99 (µs), 64 → 8 credits |
| --- | --- | ---: | ---: | ---: |
| Unpaced | None | 729.58 → 685.88 | 92.98 → 15.08 | — |
| Unpaced | Required | 396.31 → 385.73 | 213.32 → 32.60 | — |
| 250k offers/s | None | 250.01 → 250.00 | 7.26 → 7.14 | 39.25 → 39.30 |
| 250k offers/s | Required | 249.96 → 253.44 | 31.92 → 24.52 | 47.39 → 813.83 |

At saturation, reducing credit cut p99 by 83.6% for None and 84.7% for Required by paired median, and cut completed throughput by 6.5% and 2.7% respectively. At the fixed offered rate, whole-cohort throughput was approximately 250k messages/s in every lane. The Required lane's scheduled p99 was highly variable with eight credits, so its lower offer-to-delivery p99 is an unreliable guide to total latency. The benefit of a smaller credit window depends on the offered rate and burst behavior.

[Archive and verification commands](ARCHIVE.md)
