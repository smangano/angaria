# Step 8.3 recorded producer segmentation

Framework **0.8.3** adds per-Task, on-demand producer log segments. A small control file anchors the committed tail and stable references. Physical segment files can grow within the configured byte budget, and accepted records stay available for replay through rotation and producer replacement. Use fresh Sessions with native format **5.6**. [Producer segment contract](../../../docs/producer-log.md#on-demand-producer-segments) · [Runnable lesson](../../../docs/primer.md#28-record-and-replay-through-producer-log-segments)

## Measurement

The same uninstrumented Release adapter compares Angaria Fixed None, Angaria Segmented None, and pinned nanomsg IPC on each host. The two Angaria lanes use a 64 MiB producer budget, a 64-slot Queue, Strict selection, Spin receive, and no processing acknowledgment. Segmented uses 256 KiB extent files. The nanomsg profile requests 131,072-byte socket buffers and polls IPC. Each workload runs four rounds with rotated profile order, 2,048 warmup frames, and 16,384 measured frames per attempt. Each host verifies 589,824 formal completions across its 36 attempts.

The expected tradeoff is lower initial and live file reservation at the cost of work on the first send in each new extent. The unpaced workloads measure saturated 64-byte and 1,024-byte frames. The paced workload schedules 100,000 offers/s at 1,024 bytes for a same-rate latency comparison. Delivery p99 runs from actual offer to delivery. Scheduled-to-delivery p99 also includes the interval between a scheduled offer and the actual offer.

The timed sender records the interval from publication ID issuance to accepted send. The replay uses the first record ordinal in each extent to identify first sends after rotation, including any Queue wait in that interval. It verifies file identities, logical offsets and the committed tail from storage snapshots taken after timing. Reported file sizes cover the producer control/log file and segments. Reported allocated bytes use filesystem block counts for those files.
