# Step 8.4 disk-limited recorded producer qualification

Framework **0.8.4** adds a recorded profile that grows as its filesystem permits. The configured segment size bounds the size of each payload or index mapping. Queue credit bounds live delivery independently of the log's history. Use fresh Sessions with native format **5.7** and producer format **3.2**. [Producer contract](../../../docs/producer-log.md#disk-limited-recording) · [Runnable lesson](../../../docs/primer.md#29-keep-the-queue-small-as-the-recording-grows)

## Measurement

The same Release adapter compares Angaria Fixed None, Angaria Bounded Segmented None, Angaria Disk-Limited None, and pinned nanomsg IPC on each host. Each lane uses one producer and one consumer. The formal comparison uses four rounds, 2,048 warmup frames, and 16,384 measured frames per attempt. It includes unpaced 64-byte and 1,024-byte traffic and 1,024-byte traffic at 100,000 offers/s. All recorded comparisons use reliable direct Queues. Both segmented lanes use 256 KiB extents. The expected benefit is bounded live mappings and heap state as history grows. Index materialization and mapping may affect the send and delivery paths, especially when an extent rotates.

The long cohort compares the two segmented profiles using 262,144 measured 1,024-byte frames and an eight-slot Queue. The actors sample resident memory while the Queue is live. The benchmark streams timing sidecars in bounded batches. It separately times producer reattachment, historical ID lookup, archive capture, and the first replayed record after the timed transfer. Process resident memory and allocated producer files use separate units. File cache managed by the operating system is outside the runtime's mapping and heap budget.

Linux ARM64 pinned the producer to CPU 2 and the consumer to CPU 3. It showed 99.8–100% aggregate idle CPU before the matched comparison. macOS ARM64 ran unpinned. Its preliminary check showed 80.9–85.4% idle. Immediately before the formal cohort, the first sample was 66.4% idle and the next two were 80.2% and 81.4%. Four Codex helpers were active and macOS reported no thermal or performance warning. The macOS ARM64 long cohort began at 83.4–85.6% idle. Comparisons are paired within each host.

## Linux ARM64 matched results

| Workload | Profile | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) | Send acceptance p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B unpaced | Angaria Fixed None | 781.3 | 88.7 | 3.4 | — |
| 64 B unpaced | Angaria Bounded Segmented None | 739.1 | 92.1 | 3.3 | — |
| 64 B unpaced | Angaria Disk-Limited None | 698.2 | 91.9 | 3.6 | — |
| 64 B unpaced | nanomsg | 627.8 | 23.4 | 1.9 | — |
| 1,024 B unpaced | Angaria Fixed None | 226.4 | 44.4 | 10.5 | — |
| 1,024 B unpaced | Angaria Bounded Segmented None | 210.3 | 48.2 | 11.8 | — |
| 1,024 B unpaced | Angaria Disk-Limited None | 203.8 | 84.1 | 23.6 | — |
| 1,024 B unpaced | nanomsg | 214.2 | 535.2 | 6.3 | — |
| 1,024 B at 100k/s | Angaria Fixed None | 100.0 | 21.0 | 11.9 | 48.6 |
| 1,024 B at 100k/s | Angaria Bounded Segmented None | 100.0 | 33.3 | 14.2 | 124.4 |
| 1,024 B at 100k/s | Angaria Disk-Limited None | 100.0 | 66.1 | 32.5 | 186.8 |
| 1,024 B at 100k/s | nanomsg | 100.0 | 27.2 | 5.0 | 27.3 |

Each value is the median of four attempts. Paired disk-limited throughput fell 5.5% at 64 B and 3.1% at 1,024 B unpaced against bounded segmentation. Both drops repeated in every pair. The paced lanes held 100,000 deliveries/s. At 1,024 B, paired offer-to-delivery p99 rose 73.2% unpaced and 94.7% paced. Paired scheduled-to-delivery p99 rose 50.3% in the paced workload. [Linux ARM64 summary and ranges](neo-comparison-summary.json)

The 1,024 B unpaced raw traces show a median increase of 2.32 ms summed across the accepted sends. The matched payload-boundary sends accounted for 2.16 ms, index-only boundary sends for 0.23 ms, and other sends for −0.10 ms. These values are medians calculated independently over the four pairs. At 100,000 offers/s, the first 16 message positions at each rotation held the slowest 1% of scheduled deliveries in every recorded segmented and disk-limited round. Those positions covered 7.71% of all samples. Outside those windows, offer-to-delivery p99 was 27.7 µs for bounded segmentation and 63.8 µs for disk-limited recording. [Reproduce the rotation analysis](ARCHIVE.md#replay-the-original-attempts-and-regenerate-the-figures)

## macOS ARM64 matched results

| Workload | Profile | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) | Send acceptance p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B unpaced | Angaria Fixed None | 1,441.9 | 36.5 | 2.0 | — |
| 64 B unpaced | Angaria Bounded Segmented None | 1,237.7 | 42.0 | 2.0 | — |
| 64 B unpaced | Angaria Disk-Limited None | 1,137.5 | 60.5 | 2.0 | — |
| 64 B unpaced | nanomsg | 973.6 | 23.0 | 2.0 | — |
| 1,024 B unpaced | Angaria Fixed None | 355.8 | 56.0 | 34.5 | — |
| 1,024 B unpaced | Angaria Bounded Segmented None | 314.6 | 53.5 | 30.5 | — |
| 1,024 B unpaced | Angaria Disk-Limited None | 289.3 | 72.0 | 34.0 | — |
| 1,024 B unpaced | nanomsg | 438.0 | 333.5 | 4.0 | — |
| 1,024 B at 100k/s | Angaria Fixed None | 100.0 | 34.0 | 24.0 | 139.0 |
| 1,024 B at 100k/s | Angaria Bounded Segmented None | 100.0 | 56.0 | 31.5 | 196.0 |
| 1,024 B at 100k/s | Angaria Disk-Limited None | 100.0 | 70.5 | 35.5 | 319.0 |
| 1,024 B at 100k/s | nanomsg | 100.0 | 21.5 | 4.0 | 21.5 |

Each value is the median of four attempts. Against bounded segmentation, paired unpaced throughput fell 10.7% for 64 B and 8.1% for 1,024 B, with a decrease in every pair. All lanes met the paced schedule on average. The disk-limited median first-send p99 at payload rotation was 426 µs for the paced workload, compared with 274 µs for bounded segmentation. Between rotations, send acceptance p99 was 30.5 µs and 28.5 µs respectively. [macOS ARM64 summary and ranges](mac-comparison-summary.json)

The paired 1,024 B unpaced traces added 4.63 ms to the sum of send intervals, with 4.14 ms of the paired median at positions that created neither a payload nor an index extent. The 38 predicted first touches of a new 16 KiB index page within an existing extent accounted for 1.83 ms of that sum. Producer major page faults increased by a median of 41.5 per run, consistent with an index-page cost. Fault counters cover the entire producer phase. CPU time per completed publication rose from 5.88 to 6.24 µs.

At 100,000 offers/s, the first 16 positions at each rotation covered 7.71% of the workload and contained a median 28.2% of the disk-limited lane's slowest 1%. Outside those windows, scheduled-to-delivery p99 rose from 73.5 to 257.0 µs. Schedule-to-offer p99 rose from 39.5 to 227.5 µs, and offer-to-delivery p99 rose from 43.5 to 57.0 µs. These percentiles describe separate distributions. Send intervals include credit waits, and a rotation can affect traffic beyond the measured window. The raw traces show that extra index extent allocations explain only part of the cost. [Reproduce the rotation analysis](ARCHIVE.md#replay-the-original-attempts-and-regenerate-the-figures)

[Archived figure · Matched throughput and delivery p99 on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-8-disk-limited-recording)

## Long recorded history

Both hosts retained 311.75 MiB in the bounded segmented lane and 322.00 MiB in the disk-limited lane, including 10.25 MiB of lookup index files. The table gives the median of two attempts. RSS was measured at the final live checkpoint before the actors closed their handles.

| Host | Profile | Producer RSS (MiB) | Consumer RSS (MiB) | Completed throughput (k messages/s) | Offer-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Angaria Bounded Segmented None | 335.55 | 339.82 | 203.7 | 44.5 |
| Linux ARM64 | Angaria Disk-Limited None | 5.43 | 5.58 | 191.8 | 63.1 |
| macOS ARM64 | Angaria Bounded Segmented None | 339.13 | 339.26 | 242.9 | 52.5 |
| macOS ARM64 | Angaria Disk-Limited None | 4.58 | 4.64 | 235.7 | 59.5 |

Across the five disk-limited checkpoints, median live RSS stayed below 5.6 MiB per actor on Linux ARM64 and below 4.8 MiB on macOS ARM64. The measured bounds describe these configurations, which use an eight-slot Queue and 256 KiB extents. [Linux ARM64 long-run summary](neo-long-summary.json) · [macOS ARM64 long-run summary](mac-long-summary.json)

[Archived figure · Live producer and consumer RSS while recorded history grows](../HISTORICAL-FIGURES.md#milestone-8-disk-limited-recording)

| Host | Profile | Producer reattach (ms) | Oldest ID lookup (µs) | Archive capture (ms) | First replay (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Angaria Bounded Segmented None | 136.75 | 5.8 | 129.52 | 6.1 |
| Linux ARM64 | Angaria Disk-Limited None | 162.41 | 412.7 | 158.02 | 81.6 |
| macOS ARM64 | Angaria Bounded Segmented None | 104.37 | 7.5 | 84.76 | 3.5 |
| macOS ARM64 | Angaria Disk-Limited None | 114.88 | 451.5 | 91.04 | 49.5 |

The history operations happened after the transfer. Producer reattach and archive capture validate the committed prefix. The historical lookup can open and map older index and payload extents as it searches. These trials reused the host's existing filesystem cache.

## Native validation and evidence

macOS ARM64 passed 1,264 ordinary strict tests and Linux ARM64 passed 1,279. Both hosts passed the separate capacity-limited public API test. macOS ARM64 reached real allocation exhaustion after 956 frames on a disposable 64 MiB APFS image. Linux ARM64 reached exhaustion after 168 frames on a 12 MiB tmpfs mounted in a private namespace. In both cases a new send returned `LogFull`, the outstanding message could still be received, and the first record could be replayed. Freeing an unrelated preallocated file let the same rejected ID succeed. The regular suite skips this test without the explicit isolated-volume environment.

The pinned source is `f4bca536e3395fbf201899bfa14135a40ee68244`. The archive includes the initial macOS ARM64 runs that exposed an outdated inspection expectation for native version 5.7 and the sandbox restriction on ephemeral coordination descriptors. The final strict run used the corrected fixture and native IPC permissions. [Build and source provenance](provenance.json) · [Archive and replay](ARCHIVE.md)
