# Step 8.2 ephemeral Queue qualification

Framework **0.8.2** adds bounded, same-host ephemeral Queues for direct sends and dedicated acknowledgment-free Sources. An ephemeral Queue reserves its payload slots and progress in shared memory. The producer writes no retained payload log, and a replacement starts a fresh Queue generation. The native Session format is **5.5**. Use fresh development Sessions. [Transport contract](../../../docs/ephemeral-queue.md) · [Runnable lesson](../../../docs/primer.md#27-send-live-telemetry-through-an-ephemeral-queue)

## Correctness and measurement

Strict Release enabled diagnostics and `-Wall -Wextra -Werror`. The cases cover full-Queue rejection, order, payload bounds, live acceptance and retry, zero-copy borrow lifetime, independent-process replacement of either peer, and an active topology without a persistent ring, transport, or progress file for the ephemeral Queue. The recorded archive remains available for recorded Queues.

Both hosts measured commit `7849a857061355879da85de4e554871408555e93` using the same uninstrumented adapter and pinned nanomsg dependency. Each attempt used independent producer and consumer processes. Both Angaria profiles used Strict selection and Spin with a 64-slot Queue and no processing acknowledgment. Ephemeral receive holds its slot until the next call. Recorded None returns transport credit at delivery. The nanomsg adapter requested 131,072-byte socket buffers and used IPC polling.

The expected benefit was lower delivery cost and higher throughput from avoiding the recorded append. The unpaced workload drives each transport as fast as it can complete. The paced workload schedules 100,000 offers/s so delivery latency can be compared at a common rate. An attempt warms up with 2,048 messages and verifies the identities, payload hashes, FIFO order, and completion of all 16,384 measured messages. Each host ran four rounds with rotated profile order, verifying **589,824** measured completions.

The configured 64 slots use 8,448 bytes of shared storage for 64-byte messages and 69,888 bytes for 1,024-byte messages, including control and slot headers. After rounding to host pages, those mappings are 16 KiB and 80 KiB on macOS ARM64 and 12 KiB and 72 KiB on Linux ARM64.

Throughput counts verified completions per second. Offer-to-delivery p99 starts when the producer offers a message. Scheduled-to-delivery p99 additionally includes any producer delay before the offer. The tables use the median of four per-attempt measurements for each metric. The chart shows each range.

[Archived figure · Matched throughput and delivery latency for macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-8-ephemeral-queue)

## macOS ARM64

The three preflight samples reported 83–86% aggregate idle CPU. Four background Codex helpers used about one core each. The host reported no thermal warning. All **1,251** strict tests passed. The four public ephemeral tests also passed after the Linux ARM64 GCC 11 test-fixture adjustment.

| Workload | Profile | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: |
| 64 B unpaced | Angaria Ephemeral None | 3,248.3 | 7.5 | — |
| 64 B unpaced | Angaria Recorded None | 1,428.5 | 35.5 | — |
| 64 B unpaced | nanomsg | 1,008.1 | 35.0 | — |
| 1,024 B unpaced | Angaria Ephemeral None | 614.5 | 104.0 | — |
| 1,024 B unpaced | Angaria Recorded None | 366.5 | 66.5 | — |
| 1,024 B unpaced | nanomsg | 466.8 | 330.5 | — |
| 64 B at 100k offers/s | Angaria Ephemeral None | 100.0 | 1.0 | 1.0 |
| 64 B at 100k offers/s | Angaria Recorded None | 100.0 | 6.0 | 64.5 |
| 64 B at 100k offers/s | nanomsg | 100.0 | 19.0 | 19.0 |

In the unpaced 64-byte case, ephemeral throughput rose **148.3%** by paired median and delivery p99 fell **70.2%**. The unpaced 1,024-byte case gained **70.1%** in paired median throughput, with delivery p99 **59.1% higher** (range **+29.6% to +87.3%**) than Recorded None. The 64-byte paced case reduced offer-to-delivery p99 from **6.0 to 1.0 µs** at the same completed rate.

Some paced p50 measurements fell within the same clock tick. The first collector stopped while dividing by a zero baseline p50 after retaining every raw attempt. The archive includes its original manifest and the replacement summary reconstructed by strict replay. The zero-valued absolute measurements remain in the summary, and the undefined paired p50 percentage is omitted. The [stderr supplement](ARCHIVE.md#restore-recovered-collector-stderr) preserves the original traceback and the two initial wide-payload setup tracebacks.

## Linux ARM64 ran producer and consumer on distinct CPUs (2 and 3). All **1,266** strict tests passed on GCC 11 after initializing all fields of the test's archive filter. That fixture adjustment is `a32338d`. Timed builds on both hosts use the same original runtime revision.

| Workload | Profile | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: |
| 64 B unpaced | Angaria Ephemeral None | 1,544.7 | 4.5 | — |
| 64 B unpaced | Angaria Recorded None | 834.0 | 81.4 | — |
| 64 B unpaced | nanomsg | 621.7 | 23.2 | — |
| 1,024 B unpaced | Angaria Ephemeral None | 287.6 | 225.0 | — |
| 1,024 B unpaced | Angaria Recorded None | 229.0 | 43.0 | — |
| 1,024 B unpaced | nanomsg | 215.7 | 531.4 | — |
| 64 B at 100k offers/s | Angaria Ephemeral None | 100.0 | 1.5 | 1.5 |
| 64 B at 100k offers/s | Angaria Recorded None | 100.0 | 5.5 | 11.1 |
| 64 B at 100k offers/s | nanomsg | 100.0 | 23.5 | 23.5 |

Relative to Recorded None, unpaced 64-byte throughput improved **85.1%** by paired median (range **+84.4% to +85.8%**), and delivery p99 fell **94.6%**. Unpaced 1,024-byte throughput improved **25.6%** (range **+25.4% to +25.7%**), with p99 **424.4% higher** (range **+397.2% to +464.8%**). At 100k 64-byte offers/s, ephemeral reduced delivery p99 **73.4%** by paired median.

## 1,024-byte tail follow-up

A separate four-round run scheduled 100,000 1,024-byte offers/s on each host. All three profiles completed approximately 100,000 messages/s on both hosts. The ephemeral offer-to-delivery p99 was lower than Recorded None in every pair. The unpaced p99 increase occurs alongside higher achieved throughput. The fixed-rate test reproduces the payload size at a common throughput.

| Host | Profile | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Angaria Ephemeral None | 100.0 | 3.5 | 5.5 |
| macOS ARM64 | Angaria Recorded None | 100.0 | 31.5 | 138.5 |
| macOS ARM64 | nanomsg | 100.0 | 21.0 | 21.0 |
| Linux ARM64 | Angaria Ephemeral None | 100.0 | 4.0 | 4.1 |
| Linux ARM64 | Angaria Recorded None | 100.0 | 19.0 | 49.2 |
| Linux ARM64 | nanomsg | 100.0 | 27.3 | 27.4 |

The producer sidecars give a lower bound on how many later sends had already returned by the time each frame was delivered. The calculation counts send-return timestamps strictly before delivery. The clock cannot establish order within one tick. The median per-attempt p99 of that count for unpaced 1,024-byte traffic was **62** for Ephemeral None on both hosts, versus **25.5** for Recorded None on macOS ARM64 and **7** on Linux ARM64. At the matched rate it was **0** for Ephemeral None, versus **3** on macOS ARM64 and **2** on Linux ARM64 for Recorded None. The unpaced tail increase coincides with the ephemeral ring operating near its 64-slot capacity. The paced results show lower latency for the same payload size at equal offered rates. [Backlog bounds and per-attempt counts](wide-backlog.json)

Each host replayed **9 smoke**, **36 primary**, and **12 wide-payload follow-up** attempts from the original sidecars. [macOS ARM64 primary](mac-comparison-summary.json) · [Linux ARM64 primary](neo-comparison-summary.json) · [macOS ARM64 follow-up](mac-wide-paced-summary.json) · [Linux ARM64 follow-up](neo-wide-paced-summary.json) · [Build provenance](provenance.json) · [Archive and restoration](ARCHIVE.md)
