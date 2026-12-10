# Linux ARM64 follow-up on the ephemeral QueueFull return

**Linux ARM64 confirmed the gain under one-slot backpressure.** Throughput increased from **81,565 to 793,736 messages/s** and delivery p99 fell from **13.16 to 2.24 µs**. All 12 paired measurements favored the candidate on both metrics. Producer CPU per completed message fell from **12.25 to 1.26 µs**, an **89.7%** paired reduction, even with about 9.2% more QueueFull retries. The hosted ARM64 trial showed the same effect, with 150,876 to 881,948 messages/s and delivery p99 falling from 7.51 to 2.09 µs.

| Linux ARM64 workload | Stock completed throughput (messages/s) | Candidate completed throughput (messages/s) | Stock delivery p99 (µs) | Candidate delivery p99 (µs) | Paired throughput change |
|---|---:|---:|---:|---:|---:|
| One slot, unpaced | 81,565 | 793,736 | 13.16 | 2.24 | +871.8% |
| 64 slots, unpaced | 1,557,663 | 1,558,445 | 4.00 | 4.30 | +0.1% |
| 64 slots, paced at 100k/s | 99,998 | 99,998 | 1.44 | 1.44 | 0.0% |

Throughput and latency columns give the absolute medians for each build. The last column uses the median within-pair change. The unpaced 64-slot p99 change was **+4.3%**, within the **7.2%** median absolute change in stock-vs-stock trials. Both 64-slot workloads saw median zero QueueFull retries. The paced p99 from scheduled offer was 1.53 µs on stock and 1.52 µs on the candidate.

![One-slot benchmark medians on Linux ARM64 and hosted Linux ARM64](linux-arm64-results.png)

## Method and evidence

Linux ARM64 ran Linux on Neoverse-N1 with GCC 11.4.0. Both strict Release builds used the same 64-byte ephemeral comparison worker with diagnostics disabled. The producer was pinned to CPU 2 and the consumer to CPU 3. Pre-timing snapshots measured **99.5–100% idle** on those cores. Each of the three independent repetitions used the original hosted plan with 2,048 warmups and 16,384 measured messages per attempt. Each of the 12 rounds for a workload compared stock, candidate and the same stock binary repeated as a control.

The Linux ARM64 run completed **108 attempts** and **1,769,472 verified measured messages**. Stock is `2b9f378` and the candidate is `bd86735`. The checksum-verified archive includes the original outputs and load samples as well as the transfer log. Raw replay passed on Linux ARM64 and again from the benchmark archive.

[macOS ARM64 follow-up](REPORT.md) · [Linux ARM64 archive and replay](LINUX-ARM64-ARCHIVE.md) · [Hosted experiments](../REPORT.md)
