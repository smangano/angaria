# Step 8.3 recorded producer segmentation

Framework **0.8.3** adds per-Task, on-demand producer log segments. A small control file anchors the committed tail and stable references. Physical segment files can grow within the configured byte budget, and accepted records stay available for replay through rotation and producer replacement. Use fresh Sessions with native format **5.6**. [Producer segment contract](../../../docs/producer-log.md#on-demand-producer-segments) · [Runnable lesson](../../../docs/primer.md#28-record-and-replay-through-producer-log-segments)

## Measurement

The same uninstrumented Release adapter compares Angaria Fixed None, Angaria Segmented None, and pinned nanomsg IPC on each host. Each lane uses one producer and one consumer. The Angaria lanes use a 64 MiB producer budget, a 64-slot Queue, Strict selection, Spin receive, and no processing acknowledgment. Segmented uses 256 KiB extent files. The nanomsg profile requests 131,072-byte socket buffers and polls IPC. Each workload runs four rounds with rotated profile order, 2,048 warmup frames, and 16,384 measured frames per attempt. Each host verifies 589,824 formal completions across its 36 attempts.

The expected tradeoff is lower initial and live file reservation at the cost of work on the first send in each new extent. The unpaced workloads measure saturated 64-byte and 1,024-byte frames. The paced workload schedules 100,000 offers/s at 1,024 bytes for a same-rate latency comparison. Delivery p99 runs from actual offer to delivery. Scheduled-to-delivery p99 also includes the interval between a scheduled offer and the actual offer.

The timed sender records the interval from publication ID issuance to accepted send. The replay uses the first record ordinal in each extent to identify first sends after rotation, including any Queue wait in that interval. It verifies file identities, logical offsets and the committed tail from storage snapshots taken after timing. Reported file sizes cover the producer control/log file and segments. Reported allocated bytes use filesystem block counts for those files.

macOS ARM64 ran without actor pinning. The three samples before the formal runs showed 80.2–82.9% aggregate CPU idle, with four Codex helpers and Spotlight indexing active. macOS reported no thermal or performance warning. Linux ARM64 pinned the producer to CPU 2 and the consumer to CPU 3. Its three pre-run samples showed 99.6–100% aggregate CPU idle. Compare profiles within each host since scheduling and CPU affinity differ.

## Linux ARM64 results

| Workload | Profile | Completed throughput (k msg/s) | Offer-to-delivery p99 (µs) | Send acceptance p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B unpaced | Angaria Fixed None | 827.0 | 82.0 | 2.8 | — |
| 64 B unpaced | Angaria Segmented None | 775.0 | 75.5 | 2.4 | — |
| 64 B unpaced | nanomsg | 606.9 | 23.0 | 2.0 | — |
| 1,024 B unpaced | Angaria Fixed None | 230.1 | 42.1 | 9.2 | — |
| 1,024 B unpaced | Angaria Segmented None | 213.7 | 47.5 | 10.9 | — |
| 1,024 B unpaced | nanomsg | 214.6 | 529.9 | 6.4 | — |
| 1,024 B at 100k/s | Angaria Fixed None | 100.0 | 18.7 | 9.7 | 48.9 |
| 1,024 B at 100k/s | Angaria Segmented None | 100.0 | 35.6 | 10.0 | 124.4 |
| 1,024 B at 100k/s | nanomsg | 100.0 | 27.4 | 5.2 | 27.5 |

Each value is the median across four attempts. Paired unpaced throughput fell 6.3% for 64 B and 7.0% for 1,024 B in all four rounds. Offer-to-delivery p99 improved for 64 B and rose for 1,024 B. Paced throughput held at the requested rate, but offer-to-delivery p99 rose 98.1% and scheduled-to-delivery p99 rose 153.4% on a paired basis. Both increases repeated across all four rounds. [Linux ARM64 summary and ranges](neo-comparison-summary.json)

## macOS ARM64 results

| Workload | Profile | Completed throughput (k msg/s) | Offer-to-delivery p99 (µs) | Send acceptance p99 (µs) | Scheduled-to-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B unpaced | Angaria Fixed None | 1,460.5 | 37.5 | 2.0 | — |
| 64 B unpaced | Angaria Segmented None | 1,273.3 | 39.5 | 2.0 | — |
| 64 B unpaced | nanomsg | 983.0 | 19.5 | 2.0 | — |
| 1,024 B unpaced | Angaria Fixed None | 354.8 | 44.5 | 32.0 | — |
| 1,024 B unpaced | Angaria Segmented None | 321.2 | 51.5 | 29.5 | — |
| 1,024 B unpaced | nanomsg | 440.7 | 338.5 | 4.0 | — |
| 1,024 B at 100k/s | Angaria Fixed None | 100.0 | 35.0 | 21.0 | 140.0 |
| 1,024 B at 100k/s | Angaria Segmented None | 100.0 | 51.5 | 32.0 | 195.0 |
| 1,024 B at 100k/s | nanomsg | 100.0 | 20.0 | 4.0 | 20.5 |

Each value is the median across four attempts. Paired throughput fell 13.3% for 64 B and 10.0% for 1,024 B unpaced, with all four paired rounds slower in each workload. Paced runs held the requested rate. The paired scheduled-to-delivery p99 rose 43.1%, with increases of 10.2–63.1% across the four rounds. [macOS ARM64 summary and ranges](mac-comparison-summary.json)

[Archived figure · Completed throughput, offer-to-delivery p99 and the p99 of the first send in a new segment on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-8-recorded-segmentation)

## Allocation and rotation cost

The fixed lane allocated 64 MiB in one producer file. The segmented lane ended at 4.75 MiB in 20 files for 64 B frames and 21.75 MiB in 88 files for 1,024 B frames, including the control file and extents written during warmup. The same file sizes and measured rotation counts repeated in every round. There were 16 measured rotations per 64 B attempt and 77 per 1,024 B attempt. At those counts the per-attempt nearest-rank first-send p99 is the longest measured rotation send.

| Workload | Linux ARM64 first-send p99 (µs) | macOS ARM64 first-send p99 (µs) |
| --- | ---: | ---: |
| 64 B unpaced | 126.8 | 264.5 |
| 1,024 B unpaced | 144.9 | 334.0 |
| 1,024 B at 100k/s | 158.9 | 327.0 |

Values are medians of the four per-attempt percentiles.

The raw samples concentrate the unpaced throughput cost at rotation. At the same message positions in the fixed and segmented streams, the sum of first-send intervals increased by a paired median of 1.74 ms and 7.85 ms on Linux ARM64 for 64 B and 1,024 B. Total run time increased by 1.33 ms and 5.34 ms. On macOS ARM64, the corresponding first-send sums rose 2.96 ms and 12.99 ms, and total run time rose 1.73 ms and 5.13 ms. Sends between rotations took less total time in every pair on both hosts and offset some of the slowdown. Neither 1,024 B profile encountered a full Queue at those positions in the unpaced runs. First-send intervals cover allocation, mapping, scheduling, and any Queue waits together.

At 100,000 offers/s, the first 16 message positions at each rotation span 7.52% of the workload. On Linux ARM64 they contained all of the slowest 1% of scheduled-to-delivery samples in every segmented round. The identical positions in the fixed runs contained a median of 5.2% of that tail. Outside those positions, Linux ARM64's p99 ranged from 44.7 to 46.8 µs segmented and from 48.7 to 50.0 µs fixed. On macOS ARM64 the median shares of the slowest 1% inside the windows were 96.0% segmented and 8.5% fixed. Delays around the boundary carried over to enough following messages to raise overall p99 even though the first send in each extent was less than 1% of measured sends. [Reproduce both rotation analyses](ARCHIVE.md#verify-attempts-and-regenerate-the-chart)

The 256 KiB setting deliberately rotates often in this short study. The data measure that setting and a single recorded producer/consumer pair. An application's rotation rate depends on its extent size, record layout, and message volume.

## Native validation and evidence

The strict Release suites passed 1,259 tests on macOS ARM64 and 1,274 on Linux ARM64. The segmentation tests exercise interrupted creation before rename, a prepared extent before tail publication, process death after tail publication, and a real file-size-limit failure followed by a successful append. They also cover borrowed records, retry references across extents, replay cuts, capacity exhaustion, and a missing committed extent. The new primer lesson records and replays across multiple extents through the public API.

Both strict suites and all timed attempts used `e14398500648fdd32db935beb90a5b33286bbe4c`. The archive also retains the first macOS ARM64 strict run, which exposed stale Task-layout bytes in the mutation-journal fixture. The fixture was corrected before the pinned qualification. [Source and build provenance](provenance.json) · [Evidence and restoration](ARCHIVE.md)
