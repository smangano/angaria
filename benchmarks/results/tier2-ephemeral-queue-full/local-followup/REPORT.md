# Local follow-up on the ephemeral QueueFull return

**The hosted macOS paced throughput loss did not repeat on macOS ARM64.** Stock and candidate both sustained 100,000 messages/s at 64 slots in the short runs and again with 262,144 measured messages per run. There were zero QueueFull retries across all 48 paced attempts, including the stock controls. Delivery p99 and p99 from scheduled offer were below the 1 µs clock resolution. The earlier hosted run used the same 100k/s offer rate and showed a 6.1% median paired throughput loss.

| macOS ARM64 workload | Matched rounds | Stock completed throughput (messages/s) | Candidate completed throughput (messages/s) | Stock delivery p99 (µs) | Candidate delivery p99 (µs) | Paired throughput change |
|---|---:|---:|---:|---:|---:|---:|
| One slot, unpaced | 12 | 36,928 | 2,356,568 | 30 | 1 | +6,323% |
| 64 slots, short unpaced | 12 | 4,630,226 | 4,512,959 | 4 | 1 | −3.1% |
| 64 slots, long unpaced | 4 | 4,629,888 | 4,676,937 | 2.5 | 1 | +2.7% |
| 64 slots, short at 100k/s | 12 | 100,000 | 100,000 | <1 | <1 | 0.0% |
| 64 slots, long at 100k/s | 4 | 100,000 | 100,000 | <1 | <1 | 0.0% |

Throughput and latency columns give the absolute medians for each build. The last column uses the median of the changes within each pair.

![Stock and candidate medians for the local QueueFull follow-up](results.png)

## Backpressure and no-pressure workloads

All 12 matched one-slot trials favored the direct error return for both throughput and delivery p99. Producer CPU fell from **27.07 to 0.42 µs per completed message** even though retries rose from about 16,307 to 19,903 per attempt. The producer still retries and yields under backpressure. The measured CPU time includes the entire send loop.

The short unpaced 64-slot workload had a **3.1%** paired throughput loss, versus **3.0%** median absolute stock-vs-stock variation. The longer unpaced workload reversed direction, with a **2.7%** gain versus **3.1%** stock-vs-stock variation. These cells had median zero QueueFull retries on both builds. The results do not establish a sustained successful-send cost. Both Apple Clang send entry points use a 288-byte stack frame. The candidate changes register allocation and branch placement, so the disassembly alone cannot establish equal cost.

## Method and evidence

macOS ARM64 used an Apple M3 Ultra with macOS 27.2 and Apple Clang 21.0.0. Both builds used strict Release with diagnostics disabled, identical benchmark workers, and the native scheduler. CPU snapshots before the cohorts showed **96.8–98.6% idle** with no thermal warning. Each benchmark tests one interprocess Ephemeral Queue in acknowledgment-free mode, with a 64-byte payload and 2,048 warmup messages. The three exact repetitions of the hosted plan use 16,384 measured messages. The longer paced and unpaced cohorts each use 262,144 measured messages. Each round runs stock, candidate and a second stock measurement with alternating order.

The result is based on **132 complete attempts** and **8,060,928 verified measured messages**. The stock build is `2b9f378` and the candidate is `bd86735`. The original 250 payload files were checksum-verified on the archive and all five cohorts replayed from the archived raw samples. Linux ARM64 also confirmed the one-slot gain, rising from 81,565 to 793,736 messages/s with delivery p99 dropping from 13.16 to 2.24 µs. [Linux ARM64 follow-up](LINUX-ARM64.md)

[Hosted experiment](../REPORT.md) · [Local archive and replay](ARCHIVE.md)
