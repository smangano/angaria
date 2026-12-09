# How much does payload verification cost the benchmark?

Preparing and hashing benchmark packets consumed a substantial share of the mixed-message workload. On hosted Intel Linux, replacing that work more than doubled verified Angaria None throughput in four matched pairs. Required gained 68.6% and nanomsg gained 39.2%. Every lane ran the same transport implementation. These numbers quantify how the benchmark workload affects each transport's observed performance. [Measured worker](https://github.com/smangano/angaria/commit/f198eaabf74565998a3cb40abcbaa77296fc822b) · [Hosted x86 run](https://github.com/smangano/angaria/actions/runs/47958917873)

## Saturated mixed payloads

The producer cycled through 64, 129, 511 and 1,024 bytes. Angaria had 64 Queue credits. nanomsg used its byte-buffered IPC socket in every credit group. Each throughput counts verified messages until both actors finish. Required includes successful processing acknowledgments. Delivery p99 runs from actual offer to receipt. Columns show medians across attempts. The throughput change is the median of the per-round percentage changes.

| Host | Mode | Legacy throughput (kmsg/s) | Precomputed throughput (kmsg/s) | Paired throughput change | Legacy delivery p99 (µs) | Precomputed delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|
| Intel Linux x86-64 | Angaria None | 787 | 1,620 | +106.8% | 92.6 | 32.4 |
| Intel Linux x86-64 | Angaria Required | 571 | 963 | +68.6% | 134.0 | 89.2 |
| Intel Linux x86-64 | nanomsg | 653 | 912 | +39.2% | 226.4 | 23.9 |
| Linux ARM64 | Angaria None | 333 | 656 | +90.4% | 224.9 | 77.8 |
| Linux ARM64 | Angaria Required | 255 | 351 | +38.9% | 473.9 | 399.6 |
| Linux ARM64 | nanomsg | 325 | 476 | +46.5% | 159.0 | 121.1 |
| macOS ARM64 | Angaria None | 627 | 850 | +34.9% | 43.5 | 32.0 |
| macOS ARM64 | Angaria Required | 655 | 922 | +38.8% | 212.5 | 204.5 |
| macOS ARM64 | nanomsg | 661 | 948 | +44.0% | 27.0 | 35.5 |

All six mixed-payload throughput pairs improved on Linux ARM64 for all three transports. All four improved on Intel. On macOS ARM64, Angaria improved in all four pairs, while the nanomsg changes ranged from −29.6% to +144.8%. The six-pair A/A control ran the legacy worker in both arms with mixed payloads, 64 credits and Angaria None. Its throughput differences ranged from −1.9% to +3.3% on Intel, −14.5% to +9.7% on Linux ARM64 and −23.3% to +31.2% on Mac. These ranges describe the observed control workload.

Fixed 64-byte messages showed smaller changes. On Intel, fixed None gained 13.3% paired throughput and Required gained 11.5%. On Linux ARM64, fixed Required gained 3.7%, with delivery p99 increasing from 392 to 409 µs. On macOS ARM64, fixed None **lost 8.8%** paired throughput and p99 rose from 31 to 39 µs. The macOS ARM64 result varied across rounds, with throughput changes from −37.9% to +5.4%. Reducing the Angaria Queue to eight credits also affected the result. For mixed precomputed Required on Linux ARM64, delivery p99 fell from 400 to 59 µs and throughput went from 351k to 338k verified messages/s. [Archived figure · Linux ARM64 saturation](../HISTORICAL-FIGURES.md#benchmark-overhead) · [Archived figure · macOS ARM64 saturation](../HISTORICAL-FIGURES.md#benchmark-overhead) · [Round-level changes, retries, backlog and CPU time](aggregate.json)

![Intel saturation throughput and delivery p99 for each workload and credit setting](saturation-linux-x86.png)

## Latency at a fixed offered load

For each host, payload and credit setting, the slowest of the six median saturation throughputs defined the reference capacity. All arms then used the same absolute offer interval. A stalled producer retained every scheduled slot and caught up as credit became available. Scheduled delivery p99 includes the time waiting to start the offer. Actual delivery p99 begins when the producer starts preparing that packet. Required acknowledgment latency also includes verification after receipt.

At **428k scheduled mixed offers/s** on Intel with 64 credits, Required actual delivery p99 fell from **65.5 to 21.4 µs** and scheduled delivery p99 from **105.7 to 39.1 µs**. Both arms completed about 431k messages/s during the active-worker window. On Linux ARM64 at **191.5k offers/s**, the corresponding Required figures were **541 to 350 µs** from actual offer and **3,533 to 524 µs** from scheduled offer. The p99 delay to *start* the offer fell from 3,204 to 236 µs. The independent percentiles describe different distributions and need not add. Linux ARM64 also ran 25%, 50% and 90% of reference capacity with 64 credits.

[Archived figure · Linux ARM64 scheduled delivery p99 versus absolute offer rate](../HISTORICAL-FIGURES.md#benchmark-overhead)

On macOS ARM64 the sleeping start barrier often woke late enough to consume a substantial part of an 8,192-message paced run. The active-window throughput can exceed the nominal rate during catch-up. A second, six-pair diagnostic kept precomputed payload work, 64 credits and **470k mixed offers/s** fixed and alternated a sleeping and spinning start in the same binary. Median Required producer start lateness fell from **10.01 ms to less than the 1 µs clock resolution**, and scheduled Required p99 fell from **10.26 to 0.57 ms**. Actual Required p99 was **199 versus 195 µs**. Spinning consumes CPU before the measured interval and can change the actors' initial scheduling and power state. Use the paired start diagnostic when interpreting the macOS ARM64 paced figures. [Diagnostic source](https://github.com/smangano/angaria/commit/54226a90d80594e99462080ba00c73cc84d96dca)

## Where the cycles went on Linux ARM64

Each cell below used 65,536 completed messages. Counters represent user-space hardware events for each actor around the warmed measurement. The profile build used GCC 11.4, debug symbols, and frame pointers. The ordinary Release binary supplied all headline timings. A separate sampling pass used a 50,000-cycle period and produced 2,400–10,621 samples per role and case.

| Payload | Mode | Legacy producer cycles/msg | Precomputed producer cycles/msg | Legacy consumer cycles/msg | Precomputed consumer cycles/msg |
|---|---|---:|---:|---:|---:|
| Fixed 64 B | None | 2,210 | 1,819 | 2,681 | 2,322 |
| Fixed 64 B | Required | 3,260 | 2,954 | 5,188 | 4,852 |
| Mixed | None | 4,599 | 2,008 | 5,591 | 2,995 |
| Mixed | Required | 5,609 | 2,774 | 7,924 | 4,920 |

Inline-aware source attribution assigned **51.3% of mixed None producer** and **37.9% of consumer** legacy cycle samples to the benchmark's payload hash. The highest precomputed share was below 0.1%. Mixed None consumer instructions fell from 12,189 to 7,194 per completed message. Required fell from 16,309 to 10,311. In the precomputed Required consumer, about 11% of fixed and mixed cycle samples landed in progress publication. Each counter and sample cell ran once. Retired branches were unavailable, so there is no branch-miss rate. Linux ARM64 exposed no ARM Statistical Profiling Extension device for cache-line sharing analysis. [Counters and call graphs](neo-profile.json) · [Source-line attribution](neo-source-lines.json)

Linux classified **1,024 consumer faults as major for 65,536 Required messages**, in both payload workloads and both worker arms. None recorded zero. Producer major faults numbered 4,096 for fixed messages and 9,984 for mixed messages. Per-process fault counters independently matched perf. These counts identify a repeatable cadence. Measuring the fault address, backing mapping and duration is necessary to attribute the stalls or infer physical I/O. [Cache refills, TLB refills and faults](neo-cache-faults.json)

## Decision and next experiment

Keep the legacy worker for historical comparisons and use the precomputed worker for new transport experiments. Use one fixed offer rate across candidate and baseline, report actual and scheduled latency separately, and rerun the legacy control when qualifying a runtime change. The strongest first runtime candidate is **receipt-ledger page preparation**. On the current build, first correlate Required consumer fault addresses and long deliveries with receipt-page boundaries. Then compare lazy initialization with bounded preparation in fresh Sessions. Include mapping preparation time, resident memory, steady-state throughput, scheduled p99 and restart behavior. A prior six-pair macOS ARM64 experiment lowered median Required p99 from 140 to 68 µs with eager initialization. That experiment establishes a hypothesis for current Linux runs. [Earlier receipt-boundary experiment](../milestone-5-integration/REPORT.md)

## Measurement contract

- Each headline pair used the same binary and fresh Sessions, 512 warmup messages and 8,192 measured messages. A/B order alternated by round and cell. Linux ARM64 ran six saturation rounds. Intel and macOS ARM64 ran four. All paced cells ran four. Reported p99 is the nearest-rank percentile for each run, followed by the across-run median. Per-run maxima remain in the aggregate.
- The legacy worker generates the packet body per byte, verifies it per byte, and hashes the full packet on both sides. The precomputed worker copies the same body bytes from a prepared pattern, verifies every received byte with a comparison, and looks up a body digest. Header fields, sequence, identity, length, delivery, and Required acknowledgments are checked. Producer hashing occurs after the send-return timestamp. Consumer body verification and hashing occur after the receipt timestamp. Both contribute to completion rate, queuing and the next message.
- Linux ARM64 used pinned Neoverse N1 cores 2 and 3. GitHub used an Intel Xeon 6975P-C VM, GCC 13.3 and vCPUs 2 and 3. macOS ARM64 used an unpinned Apple M3 Ultra with Apple Clang 21. The background check recorded 79–80% aggregate idle immediately before macOS ARM64 headline timing and 83–86% before the diagnostic. The macOS ARM64 clock quantizes the observations to microseconds. Hosted timing and native ARM counters cover different architectures.
- The 804 headline attempts, 36 macOS ARM64 start-wait attempts, 24 Linux ARM64 profile attempts, smoke checks and original failed profiling attempts are retained. The measured runtime was 0.10.5. The benchmark publication uses framework build 0.10.6. [Archive, restoration and collection](ARCHIVE.md) · [Step 10.5 historical baseline](../milestone-10-release-qualification/REPORT.md)
