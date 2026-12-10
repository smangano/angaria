# Step 7.6 native qualification on macOS ARM64 and Linux ARM64

Framework **0.7.6** qualifies both directions of backpressure and tunes the recorded direct-send path. The composed test fills a Queue with bounded opaque frames, returns credit from an independent consumer, interrupts and replaces that consumer, and exercises empty-Source cancellation. It runs both acknowledgment modes. [Supported policies and platforms](../../../docs/milestones/milestone-7-native-qualification.md)

## Linux ARM64

EventFd reduced isolated idle CPU from a full core with Spin to **0.48% for an empty Source** and **0.77% for a full Queue**. Stop-to-return p99 changed from **22.1 to 322.3 µs** on receive and from **17.3 to 307.6 µs** on send. With one credit and a receiver paced at **500 messages/s**, EventFd used about **1.4% producer CPU** versus a full core with Spin, at unchanged throughput. The credit-to-accept p99 upper bound increased from **102 to 288 µs** in None and from **156 to 311 µs** in Required.

At **about 8,000 messages/s** in the 256-byte bursts, EventFd reduced receiver CPU from about **100% to 6.6% in None** and **9.8% in Required**. Delivery p99 was **319 and 359 µs**, respectively, versus **34 and 36 µs** with Spin. The EventFd lanes show pending receives on the first offers and pending sends before the qualifying receives returned credit.

In the long 64-byte stream, tuning improved paired None throughput **2.2% with EventFd** (all six pairs higher) and **2.5% with Spin**. Spin None delivery p99 rose from **12.22 to 21.10 µs**, a **59.1% paired increase** (all six pairs higher). The p99 time before the successful receive call started rose from **10.70 to 19.72 µs**. The p99 interval inside that call moved from **2.40 to 2.34 µs**. The p99 lower bound on already accepted messages ahead of the receiver rose from **6.5 to 14.0**. We kept the tuning with this measured throughput and queuing tradeoff. EventFd None delivery p99 moved from **84.08 to 85.28 µs**, with wide pair variation. Required throughput changed **+0.3% with Spin** and **−0.3% with EventFd** versus the matching baseline.

Comparing the two backends on the selected revision, long-stream Required EventFd throughput was **339.08 k messages/s** versus **418.87 k messages/s** with Spin (**−19.5% paired**). Required acknowledgment p99 was **234.42 versus 193.16 µs**. At 512 credits with 1,024-byte payloads, EventFd Required throughput was **6.7% lower** than Spin and acknowledgment p99 was **3.02 versus 2.79 ms**. Tuning changed the 512-credit Required throughput by about **−0.4%** on both backends.

Ordinary Required direct throughput and acknowledgment p99 changed **−0.1%** and **−0.2%** versus baseline. Ordinary None direct throughput changed **−0.2%**, with **+15.8%** paired delivery p99 across mixed pairs. Immediate two-route Publishing throughput changed **−1.3% in None** and **+0.2% in Required**. Its paired None delivery p99 change was **+40.9%**, with a wide range from **−81.7% to +957.4%**. Required acknowledgment p99 changed **+5.3%** across mixed pairs.

## macOS ARM64

Against the merged baseline, paired native long-stream Spin throughput changed **+1.7% in None** and **−2.0% in Required**. Ordinary Required direct throughput changed **+1.1%**, with its acknowledgment p99 changes spanning **−36.4% to +165.3%** across the pairs. Required two-route Publishing throughput changed **−3.9%** in the formal rounds and **−1.3%** in the follow-up. Publishing acknowledgment p99 varied in both cohorts.

The high-credit Required run at 1,024 bytes measured **94.5 to 200.0 µs** acknowledgment p99, **+106.8% paired** (range **−57.7% to +135.1%**). A fresh six-pair confirmation with the same binaries measured **206.0 to 171.5 µs**, **−7.9% paired** (range **−51.5% to +47.3%**). The raw call timestamps show that the median per-run p99 of messages already accepted ahead of the receiver rose from **40.5 to 87.5** in the formal cohort and fell from **87.0 to 72.5** in the follow-up. A deeper Queue is consistent with the longer acknowledgment tail. Throughput changed **+0.8%** in the formal runs and **+0.6%** in the confirmation. [macOS ARM64 confirmation summary](mac-tail-confirmation.json)

Spin used about **100% CPU** while waiting on an empty Source or full Queue in isolation. Stop-to-return p99 was **73.4 µs** for an empty receive and **52.4 µs** for the blocked producer. The burst case's 64 first offers per run typically found a receive already in progress in both acknowledgment modes.

The macOS ARM64 nanomsg two-route control delivery p99 ranged from **39 µs to 6.86 ms** in the formal cohort and **32 to 472 µs** in the confirmation. The formal control median was **51.5 µs**. The archive retains both groups and the wider tail variation in the rejected candidate's full macOS ARM64 run.

## Tuning

The first candidate (`2290a41`) reuses the Queue sequence that the producer log has already installed on a successful append. An exact retry preserves the current watermark. Errors still read the log so that a subsequent call sees any commit that preceded an uncertain result. Against merged Step 7.5, the four Linux ARM64 rounds improved sustained native None throughput **0.8% with Spin** and **1.9% with EventFd**, with all four pairs higher for each backend. Native Required throughput was flat with Spin and **0.7% lower** with EventFd. On macOS ARM64, the same change improved sustained native Spin throughput **1.4% in None** and **4.2% in Required**. Ordinary Required direct results were **−0.1% on Linux ARM64** and **−1.3% on macOS ARM64**, with mixed pairs.

The second candidate (`fbd4167`) passes an existing writer-owned Task to the synchronous ownership check without taking an extra reference. The writer still retains the Task through the operation, including a parked wait. On macOS ARM64, the matched incremental change to sustained Required Spin throughput was **+2.6%** (range **−11.0% to +3.8%**). The ordinary Required direct throughput change was **+0.4%**, with its acknowledgment p99 varying widely (**−56.9% to +153.2%**).

Linux ARM64 native None improved another **1.6% with Spin** and **2.0% with EventFd** in that second screen. The same candidate raised the buffered None Spin delivery p99 from **50.08 to 85.36 µs** across run medians (**+74.2% paired**) and its send-through-accept p99 from **2.36 to 2.98 µs** (**+25.2% paired**). All four pairs rose for both tails, at **+0.06%** paired throughput. The send metric includes application QueueFull retries. Median retries went from zero to **1,340 per run**, and the high-credit zero-retry lane had mixed delivery tails. The repeatable 64-credit cost outweighed the incremental native gains, so the formal qualification uses the first candidate. The archive retains the second screen on both hosts and its full macOS ARM64 qualification.

The no-retry high-credit None diagnostic emits at most one message per configured credit. On the selected revision, using the owning immediate API instead of the buffered immediate overload increased producer CPU per publication **5.6% on macOS ARM64** and **12.1% on Linux ARM64**. Native waiting added **2.0%** and **3.9%**, respectively, versus the owning immediate API. The first difference includes result allocation and owning result construction. The second includes the finite deadline and wait-admission path. These comparisons explain why much of the measured native overhead remains on a workload without QueueFull retries or a parked producer.

[Archived figure · Verified completed throughput, delivery p99 and acknowledgment p99 by host, workload, backend and acknowledgment mode](../HISTORICAL-FIGURES.md#milestone-7-native-qualification)

Transport panels show the selected revision and full run ranges. The latency panels use log scales. Angaria None is green, Angaria Required is blue, and nanomsg is burnt orange.

[Archived figure · Isolated producer and receiver idle CPU, stop-to-return p99 and deadline overshoot on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-7-native-qualification)

The focused probes use acknowledgment-free direct Queues. Each panel labels its measured endpoint and units.

## Method

Each host compares the Step 7.5 merge (`e62f120`) with the Step 7.6 candidate, using identical benchmark adapter sources and uninstrumented Release builds. macOS ARM64 runs Spin. Linux ARM64 runs Spin and EventFd, pinning the producer and receiver to CPUs 2 and 3. The second Publishing receiver uses CPU 4. Measured direct Queues use RoundRobin and reliable recorded delivery. The consumer returns credit at receive. Required measures delivery and processing acknowledgment separately. Both Angaria modes retain accepted records. The classic nanomsg 1.3.0 IPC controls verify delivery.

| Formal workload | Fixed Binary payload | Credits per Queue | Measured work |
| --- | ---: | ---: | --- |
| Paced peer | 64 bytes | 1 | 512 receives, scheduled every 2 ms |
| Alternating bursts | 256 bytes | 4 | 64 bursts of 16 offers every 2 ms |
| Long stream | 64 bytes | 64 | 65,536 messages, offered continuously |
| High-credit stream | 1,024 bytes | 512 | 16,384 messages, offered continuously |
| Immediate direct and two-route Publishing | 64 bytes | 64 | 16,384 direct messages or logical fan-out publications |
| Empty Source and full Queue | 64 bytes | 1 | Each run verifies eight 25 ms expirations and 128 stop requests per endpoint |

In the four credit cases, the producer uses `send_wait` and the consumer uses finite 10 ms receive slices. The arrival metric selects the first offer of each burst for which the successful receive call had already started. It measures offer-to-delivery time, including publication and scheduling. With at most 64 first offers per run, nearest-rank p99 selects the largest qualifying sample. The credit-to-accept p99 interval brackets the credit store between the qualifying receive call's start and return. It uses only sends already pending at that receive's start. The paced case controls this population most closely. Both waits can consume CPU outside the measured blocking interval. The reported phase CPU includes notification workers.

A completed direct message requires verified delivery and, in Required, acknowledgment. A completed Publishing message requires both routes. Immediate controls use buffered direct sends or the existing immediate Publishing path. The focused cancellation interval starts when a separate thread requests stop. Deadline overshoot is the time from the scheduled expiration to the operation's return. The timeout probes count process CPU, with 100% representing one fully occupied core.

Round order switches directions and rotates lanes. Tables report medians of individual runs and the range of matched per-round changes. Warmup messages are validated and excluded from the timing metrics. We expected EventFd to reduce blocked CPU and the direct-send tuning to reduce producer work, with stable immediate-send controls.

## Correctness and retained evidence

Strict Release with diagnostics and `-Wall -Wextra -Werror` passed **1,236/1,236 on macOS ARM64** and **1,251/1,251 on Linux ARM64** on the measured runtime (`2290a41`). The composed case also passed eight repetitions on each host. It exercises both acknowledgment modes on Spin and repeats them on EventFd on Linux. The primer walkthroughs verify bounded bytes, cancelable receive and full-Queue waits. [Primer lessons](../../../docs/primer.md#23-send-bounded-byte-payloads)

The selected qualification replayed **180 macOS ARM64** and **300 Linux ARM64** attempts, covering **7,974,912 completed logical publications** and **8,957,952 verified deliveries**, along with isolated timeout and cancellation samples. Also retained are both tuning screens, the extra 180 macOS ARM64 attempts on the rejected candidate, smoke runs, the 30-attempt macOS ARM64 confirmation and failed setup attempts. [Provenance](provenance.json) · [macOS ARM64 summary](mac-summary.json) · [Linux ARM64 summary](neo-summary.json) · [Archive and restoration](ARCHIVE.md)

<details>
<summary>Complete per-lane measurements and paired ranges</summary>

### Transport medians

| Host | Workload | Revision | Backend | Ack mode | Verified completions per run | Verified route deliveries per run | Verified throughput (k completions/s) | Delivery p99 (µs) | Acknowledgment p99 (µs) | Producer CPU (%) | Consumer CPU (%) |
| --- | --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | None | 512 | 512 | 0.50 | 4,277.50 | — | 99.55 | 0.21 |
| macOS ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | None | 512 | 512 | 0.50 | 4,335.00 | — | 99.52 | 0.21 |
| macOS ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | Required | 512 | 512 | 0.50 | 4,220.50 | 4,220.50 | 99.52 | 0.24 |
| macOS ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | Required | 512 | 512 | 0.50 | 4,156.50 | 4,156.50 | 99.55 | 0.23 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | None | 1,024 | 1,024 | 7.96 | 8.50 | — | 0.90 | 99.58 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | None | 1,024 | 1,024 | 7.96 | 7.00 | — | 0.90 | 99.66 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | Required | 1,024 | 1,024 | 7.96 | 11.00 | 11.00 | 1.04 | 99.62 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | Required | 1,024 | 1,024 | 7.96 | 9.50 | 10.50 | 1.08 | 99.54 |
| macOS ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | None | 65,536 | 65,536 | 1,551.98 | 32.00 | — | 68.40 | 98.61 |
| macOS ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | None | 65,536 | 65,536 | 1,572.84 | 32.00 | — | 71.70 | 98.54 |
| macOS ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | Required | 65,536 | 65,536 | 1,071.62 | 178.00 | 178.50 | 75.29 | 93.87 |
| macOS ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | Required | 65,536 | 65,536 | 1,048.73 | 189.00 | 189.00 | 74.43 | 93.24 |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | None | 16,384 | 16,384 | 368.85 | 47.50 | — | 66.03 | 98.26 |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | None | 16,384 | 16,384 | 369.44 | 45.50 | — | 66.12 | 98.25 |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | Required | 16,384 | 16,384 | 378.93 | 92.50 | 94.50 | 69.64 | 98.51 |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | Required | 16,384 | 16,384 | 384.21 | 198.50 | 200.00 | 69.95 | 97.49 |
| macOS ARM64 | Immediate direct, 64 B | Baseline | Spin | None | 16,384 | 16,384 | 1,704.87 | 28.50 | — | 65.48 | 98.35 |
| macOS ARM64 | Immediate direct, 64 B | Candidate | Spin | None | 16,384 | 16,384 | 1,712.47 | 29.00 | — | 66.04 | 98.40 |
| macOS ARM64 | Immediate direct, 64 B | Baseline | Spin | Required | 16,384 | 16,384 | 1,179.12 | 75.50 | 75.50 | 71.46 | 97.68 |
| macOS ARM64 | Immediate direct, 64 B | Candidate | Spin | Required | 16,384 | 16,384 | 1,191.32 | 111.00 | 111.00 | 73.35 | 97.25 |
| macOS ARM64 | Immediate direct, 64 B | Candidate | IPC socket | nanomsg | 16,384 | 16,384 | 1,339.62 | 11.00 | — | 100.02 | 100.05 |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Baseline | Spin | None | 16,384 | 32,768 | 697.62 | 31.00 | — | — | — |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Candidate | Spin | None | 16,384 | 32,768 | 686.82 | 14.50 | — | — | — |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Baseline | Spin | Required | 16,384 | 32,768 | 599.01 | 142.00 | 142.50 | — | — |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Candidate | Spin | Required | 16,384 | 32,768 | 575.53 | 146.00 | 146.50 | — | — |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Candidate | IPC socket | nanomsg | 16,384 | 32,768 | 441.97 | 51.50 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | None | 512 | 512 | 0.50 | 4,144.66 | — | 99.98 | 0.71 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | None | 512 | 512 | 0.50 | 4,148.27 | — | 99.98 | 0.74 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | Required | 512 | 512 | 0.50 | 4,191.86 | 4,211.52 | 99.98 | 1.05 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | Required | 512 | 512 | 0.50 | 4,185.26 | 4,207.96 | 99.97 | 1.05 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | EventFd | None | 512 | 512 | 0.50 | 4,181.30 | — | 1.39 | 1.02 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | EventFd | None | 512 | 512 | 0.50 | 4,209.03 | — | 1.45 | 1.10 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | EventFd | Required | 512 | 512 | 0.50 | 4,184.83 | 4,216.61 | 1.38 | 1.42 |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | EventFd | Required | 512 | 512 | 0.50 | 4,189.40 | 4,216.94 | 1.40 | 1.37 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | None | 1,024 | 1,024 | 7.99 | 42.34 | — | 5.24 | 99.98 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | None | 1,024 | 1,024 | 7.99 | 34.12 | — | 4.96 | 99.98 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | Required | 1,024 | 1,024 | 7.99 | 34.90 | 36.42 | 5.23 | 99.97 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | Required | 1,024 | 1,024 | 7.99 | 35.74 | 37.20 | 5.06 | 99.98 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | EventFd | None | 1,024 | 1,024 | 7.98 | 359.76 | — | 6.98 | 6.84 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | EventFd | None | 1,024 | 1,024 | 7.99 | 319.14 | — | 6.66 | 6.59 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | EventFd | Required | 1,024 | 1,024 | 7.99 | 346.54 | 353.48 | 7.73 | 9.21 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | EventFd | Required | 1,024 | 1,024 | 7.98 | 359.16 | 365.34 | 8.12 | 9.78 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | None | 65,536 | 65,536 | 694.07 | 12.22 | — | 99.94 | 99.94 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | None | 65,536 | 65,536 | 710.40 | 21.10 | — | 99.94 | 99.93 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | Required | 65,536 | 65,536 | 418.49 | 194.02 | 194.82 | 99.95 | 99.94 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | Required | 65,536 | 65,536 | 418.87 | 192.40 | 193.16 | 99.95 | 99.94 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | EventFd | None | 65,536 | 65,536 | 653.79 | 84.08 | — | 99.84 | 95.00 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | EventFd | None | 65,536 | 65,536 | 668.97 | 85.28 | — | 99.84 | 95.48 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | EventFd | Required | 65,536 | 65,536 | 340.86 | 231.66 | 232.54 | 89.85 | 99.93 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | EventFd | Required | 65,536 | 65,536 | 339.08 | 233.56 | 234.42 | 89.87 | 99.93 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | None | 16,384 | 16,384 | 216.84 | 27.54 | — | 99.95 | 99.95 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | None | 16,384 | 16,384 | 218.05 | 27.92 | — | 99.95 | 99.95 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | Required | 16,384 | 16,384 | 187.17 | 2,783.13 | 2,786.79 | 99.94 | 99.94 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | Required | 16,384 | 16,384 | 186.84 | 2,789.96 | 2,793.62 | 99.94 | 99.94 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | EventFd | None | 16,384 | 16,384 | 213.08 | 151.02 | — | 99.96 | 94.96 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | EventFd | None | 16,384 | 16,384 | 213.86 | 140.00 | — | 99.96 | 95.01 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | EventFd | Required | 16,384 | 16,384 | 174.78 | 3,008.75 | 3,012.43 | 97.09 | 99.93 |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | EventFd | Required | 16,384 | 16,384 | 174.32 | 3,020.27 | 3,023.99 | 96.91 | 99.94 |
| Linux ARM64 | Immediate direct, 64 B | Baseline | Spin | None | 16,384 | 16,384 | 834.23 | 66.34 | — | 99.96 | 99.96 |
| Linux ARM64 | Immediate direct, 64 B | Candidate | Spin | None | 16,384 | 16,384 | 831.47 | 75.60 | — | 99.96 | 99.95 |
| Linux ARM64 | Immediate direct, 64 B | Baseline | Spin | Required | 16,384 | 16,384 | 447.85 | 187.26 | 188.04 | 99.96 | 99.96 |
| Linux ARM64 | Immediate direct, 64 B | Candidate | Spin | Required | 16,384 | 16,384 | 447.83 | 185.60 | 186.38 | 99.96 | 99.95 |
| Linux ARM64 | Immediate direct, 64 B | Candidate | IPC socket | nanomsg | 16,384 | 16,384 | 597.05 | 22.70 | — | 99.98 | 99.96 |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Baseline | Spin | None | 16,384 | 32,768 | 526.63 | 46.20 | — | — | — |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Candidate | Spin | None | 16,384 | 32,768 | 525.00 | 50.26 | — | — | — |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Baseline | Spin | Required | 16,384 | 32,768 | 353.08 | 249.78 | 250.94 | — | — |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Candidate | Spin | Required | 16,384 | 32,768 | 342.08 | 328.88 | 330.18 | — | — |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Candidate | IPC socket | nanomsg | 16,384 | 32,768 | 271.14 | 24.50 | — | — | — |

### Credit return and receive wake medians

| Host | Workload | Revision | Backend | Ack mode | Sends pending before qualifying credit return per run | Credit-to-accept p99 lower bound (µs) | Credit-to-accept p99 upper bound (µs) | First-of-burst messages per run | First-of-burst messages with a pending receive per run | Pending receive first-of-burst delivery p99 (µs) |
| --- | --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | None | 511 | 17.00 | 17.50 | — | — | — |
| macOS ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | None | 511 | 9.50 | 9.50 | — | — | — |
| macOS ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | Required | 511 | 25.50 | 26.00 | — | — | — |
| macOS ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | Required | 511 | 21.00 | 22.50 | — | — | — |
| macOS ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | None | 258 | 2.00 | 3.00 | 64 | 64 | 126.50 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | None | 286 | 2.00 | 2.50 | 64 | 64 | 190.00 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | Required | 486 | 2.50 | 3.00 | 64 | 64 | 189.00 |
| macOS ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | Required | 493 | 2.00 | 3.00 | 64 | 64 | 60.00 |
| macOS ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | None | 6,686 | 28.50 | 29.50 | — | — | — |
| macOS ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | None | 9,908 | 3.00 | 4.00 | — | — | — |
| macOS ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | Required | 39,222 | 1.00 | 3.00 | — | — | — |
| macOS ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | Required | 37,219 | 1.00 | 3.00 | — | — | — |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | None | 0 | — | — | — | — | — |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | None | 0 | — | — | — | — | — |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | Required | 0 | — | — | — | — | — |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | Required | 0 | — | — | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | None | 511 | 4.44 | 109.12 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | None | 511 | 5.74 | 102.14 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | Spin | Required | 511 | 7.14 | 154.26 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | Spin | Required | 511 | 7.36 | 155.84 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | EventFd | None | 511 | 256.46 | 266.44 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | EventFd | None | 511 | 239.68 | 288.14 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Baseline | EventFd | Required | 511 | 179.10 | 217.62 | — | — | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Candidate | EventFd | Required | 511 | 234.30 | 310.96 | — | — | — |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | None | 0 | — | — | 64 | 64 | 157.24 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | None | 0 | — | — | 64 | 64 | 235.52 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | Spin | Required | 2 | 0.80 | 2.40 | 64 | 64 | 146.52 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | Spin | Required | 2 | 0.76 | 2.40 | 64 | 64 | 121.76 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | EventFd | None | 19 | 27.22 | 72.66 | 64 | 64 | 386.40 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | EventFd | None | 24 | 29.84 | 66.62 | 64 | 64 | 328.60 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Baseline | EventFd | Required | 128 | 54.72 | 80.24 | 64 | 64 | 280.08 |
| Linux ARM64 | Bursts, 4 credits, 256 B | Candidate | EventFd | Required | 146 | 40.92 | 70.76 | 64 | 64 | 338.68 |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | None | 0 | — | — | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | None | 0 | — | — | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | Spin | Required | 4,064 | 2.68 | 13.06 | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | Spin | Required | 4,979 | 2.68 | 11.82 | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | EventFd | None | 11 | 18.72 | 40.22 | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | EventFd | None | 15 | 10.80 | 15.64 | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Baseline | EventFd | Required | 13,134 | 5.42 | 12.70 | — | — | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Candidate | EventFd | Required | 14,091 | 5.36 | 12.64 | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | None | 0 | — | — | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | None | 0 | — | — | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | Spin | Required | 3,470 | 39.66 | 41.18 | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | Spin | Required | 4,015 | 39.70 | 41.16 | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | EventFd | None | 0 | — | — | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | EventFd | None | 0 | — | — | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Baseline | EventFd | Required | 2,394 | 41.70 | 43.82 | — | — | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Candidate | EventFd | Required | 2,876 | 41.10 | 43.74 | — | — | — |

### Focused deadline and cancellation medians

| Host | Workload | Revision | Backend | Ack mode | Idle CPU (%) | Stop-to-return p99 (µs) | Deadline overshoot p99 (µs) |
| --- | --- | --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Producer with a full Queue | Baseline | Spin | None | 99.72 | 50.65 | 40.69 |
| macOS ARM64 | Producer with a full Queue | Candidate | Spin | None | 99.64 | 52.38 | 43.58 |
| macOS ARM64 | Consumer with an empty Source | Baseline | Spin | None | 99.70 | 67.58 | 0.33 |
| macOS ARM64 | Consumer with an empty Source | Candidate | Spin | None | 99.72 | 73.40 | 0.31 |
| Linux ARM64 | Producer with a full Queue | Baseline | Spin | None | 99.97 | 17.58 | 42.55 |
| Linux ARM64 | Producer with a full Queue | Candidate | Spin | None | 99.97 | 17.28 | 41.53 |
| Linux ARM64 | Producer with a full Queue | Baseline | EventFd | None | 0.77 | 316.36 | 171.29 |
| Linux ARM64 | Producer with a full Queue | Candidate | EventFd | None | 0.77 | 307.56 | 170.55 |
| Linux ARM64 | Consumer with an empty Source | Baseline | Spin | None | 99.97 | 21.52 | 0.68 |
| Linux ARM64 | Consumer with an empty Source | Candidate | Spin | None | 99.97 | 22.08 | 0.72 |
| Linux ARM64 | Consumer with an empty Source | Baseline | EventFd | None | 0.57 | 344.36 | 145.31 |
| Linux ARM64 | Consumer with an empty Source | Candidate | EventFd | None | 0.48 | 322.30 | 104.03 |

### Paired transport changes

| Host | Workload | Backend | Ack mode | Verified throughput (k completions/s) | Delivery p99 (µs) | Acknowledgment p99 (µs) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Stalled, 1 credit, 64 B | Spin | None | 0.0% (0.0% to 0.0%) | +2.5% (-3.8% to +11.2%) | — |
| macOS ARM64 | Stalled, 1 credit, 64 B | Spin | Required | 0.0% (0.0% to 0.0%) | -1.8% (-8.4% to +2.7%) | -1.8% (-8.3% to +2.7%) |
| macOS ARM64 | Bursts, 4 credits, 256 B | Spin | None | 0.0% (0.0% to 0.0%) | -12.5% (-76.7% to 0.0%) | — |
| macOS ARM64 | Bursts, 4 credits, 256 B | Spin | Required | 0.0% (-0.2% to 0.0%) | -13.3% (-18.2% to +90.0%) | -8.7% (-9.1% to +81.8%) |
| macOS ARM64 | Long stream, 64 credits, 64 B | Spin | None | +1.7% (-10.7% to +4.6%) | +1.6% (0.0% to +28.1%) | — |
| macOS ARM64 | Long stream, 64 credits, 64 B | Spin | Required | -2.0% (-5.7% to +8.8%) | +0.1% (-30.0% to +28.5%) | +0.1% (-29.5% to +27.7%) |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Spin | None | +0.1% (-0.4% to +0.8%) | +4.1% (-41.3% to +32.4%) | — |
| macOS ARM64 | High credit, 512 credits, 1,024 B | Spin | Required | +0.8% (-0.3% to +5.0%) | +108.6% (-57.8% to +138.0%) | +106.8% (-57.7% to +135.1%) |
| macOS ARM64 | Immediate direct, 64 B | Spin | None | +0.2% (-5.3% to +7.6%) | 0.0% (-3.4% to +10.7%) | — |
| macOS ARM64 | Immediate direct, 64 B | Spin | Required | +1.1% (-5.3% to +5.5%) | +1.3% (-35.9% to +165.3%) | +1.3% (-36.4% to +165.3%) |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Spin | None | -0.6% (-12.3% to +11.1%) | +3.1% (-77.8% to +54.5%) | — |
| macOS ARM64 | Immediate Publishing, two routes, 64 B | Spin | Required | -3.9% (-7.6% to +11.2%) | +4.1% (-63.5% to +62.5%) | +3.3% (-63.5% to +62.5%) |
| Linux ARM64 | Stalled, 1 credit, 64 B | Spin | None | 0.0% (0.0% to 0.0%) | 0.0% (-0.8% to +1.0%) | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | Spin | Required | 0.0% (0.0% to 0.0%) | +0.2% (-2.8% to +2.2%) | +0.3% (-2.7% to +2.6%) |
| Linux ARM64 | Stalled, 1 credit, 64 B | EventFd | None | 0.0% (0.0% to 0.0%) | +0.4% (-0.1% to +1.6%) | — |
| Linux ARM64 | Stalled, 1 credit, 64 B | EventFd | Required | 0.0% (0.0% to 0.0%) | -0.4% (-0.9% to +2.4%) | -0.1% (-1.0% to +2.0%) |
| Linux ARM64 | Bursts, 4 credits, 256 B | Spin | None | 0.0% (-0.3% to +0.1%) | -13.4% (-52.0% to +55.3%) | — |
| Linux ARM64 | Bursts, 4 credits, 256 B | Spin | Required | 0.0% (0.0% to 0.0%) | +4.3% (-24.9% to +43.1%) | +4.2% (-24.2% to +39.8%) |
| Linux ARM64 | Bursts, 4 credits, 256 B | EventFd | None | +0.1% (0.0% to +0.3%) | -3.2% (-26.1% to +24.7%) | — |
| Linux ARM64 | Bursts, 4 credits, 256 B | EventFd | Required | 0.0% (-0.2% to +0.4%) | +8.2% (-28.5% to +44.3%) | +6.8% (-28.2% to +45.1%) |
| Linux ARM64 | Long stream, 64 credits, 64 B | Spin | None | +2.5% (-0.5% to +3.8%) | +59.1% (+3.5% to +196.9%) | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | Spin | Required | +0.3% (-1.3% to +1.3%) | -0.6% (-1.7% to +1.4%) | -0.7% (-1.7% to +1.4%) |
| Linux ARM64 | Long stream, 64 credits, 64 B | EventFd | None | +2.2% (+1.3% to +3.4%) | +4.5% (-48.6% to +139.0%) | — |
| Linux ARM64 | Long stream, 64 credits, 64 B | EventFd | Required | -0.3% (-2.4% to +1.0%) | +0.5% (-2.0% to +2.6%) | +0.5% (-2.0% to +2.6%) |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Spin | None | +0.5% (+0.2% to +1.0%) | +0.8% (-11.2% to +12.2%) | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | Spin | Required | -0.4% (-0.5% to +0.3%) | +0.3% (-0.2% to +0.5%) | +0.3% (-0.2% to +0.5%) |
| Linux ARM64 | High credit, 512 credits, 1,024 B | EventFd | None | +0.5% (+0.1% to +0.6%) | -7.7% (-23.5% to +43.8%) | — |
| Linux ARM64 | High credit, 512 credits, 1,024 B | EventFd | Required | -0.4% (-1.3% to +0.5%) | +0.5% (-0.1% to +1.2%) | +0.5% (-0.1% to +1.2%) |
| Linux ARM64 | Immediate direct, 64 B | Spin | None | -0.2% (-1.7% to +0.7%) | +15.8% (-3.6% to +84.3%) | — |
| Linux ARM64 | Immediate direct, 64 B | Spin | Required | -0.1% (-2.6% to +1.7%) | -0.2% (-4.5% to +2.6%) | -0.2% (-4.5% to +2.6%) |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Spin | None | -1.3% (-5.6% to +7.0%) | +40.9% (-81.7% to +957.4%) | — |
| Linux ARM64 | Immediate Publishing, two routes, 64 B | Spin | Required | +0.2% (-14.8% to +2.3%) | +5.3% (-18.3% to +86.8%) | +5.3% (-18.3% to +87.0%) |

### Paired focused wait changes

| Host | Workload | Backend | Ack mode | Idle CPU (%) | Stop-to-return p99 (µs) | Deadline overshoot p99 (µs) |
| --- | --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Producer with a full Queue | Spin | None | -0.1% (-0.2% to 0.0%) | +8.4% (-25.8% to +48.9%) | +13.6% (-14.0% to +21.8%) |
| macOS ARM64 | Consumer with an empty Source | Spin | None | +0.1% (0.0% to +0.2%) | +6.3% (-32.4% to +29.1%) | 0.0% (-37.2% to +28.9%) |
| Linux ARM64 | Producer with a full Queue | Spin | None | 0.0% (0.0% to 0.0%) | +1.5% (-32.0% to +24.8%) | -4.0% (-16.9% to +3.5%) |
| Linux ARM64 | Producer with a full Queue | EventFd | None | -1.7% (-23.8% to +125.5%) | +0.9% (-19.9% to +18.6%) | +1.1% (-19.9% to +99.7%) |
| Linux ARM64 | Consumer with an empty Source | Spin | None | 0.0% (0.0% to 0.0%) | +1.9% (-60.2% to +172.9%) | +0.4% (-15.1% to +86.8%) |
| Linux ARM64 | Consumer with an empty Source | EventFd | None | -17.9% (-37.3% to +1.7%) | -6.5% (-18.2% to -1.0%) | +19.1% (-85.0% to +97.8%) |

</details>
