# Step 8.4 disk-limited recorded producer qualification

Framework **0.8.4** adds a recorded profile that grows as its filesystem permits. The configured segment size bounds the size of each payload or index mapping. Queue credit bounds live delivery independently of the log's history. Use fresh Sessions with native format **5.7** and producer format **3.2**. [Producer contract](../../../docs/producer-log.md#disk-limited-recording) · [Runnable lesson](../../../docs/primer.md#29-keep-the-queue-small-as-the-recording-grows)

## Measurement

The same Release adapter compares Angaria Fixed None, Angaria Bounded Segmented None, Angaria Disk-Limited None, and pinned nanomsg IPC on each host. Each lane uses one producer and one consumer. The formal comparison uses four rounds, 2,048 warmup frames, and 16,384 measured frames per attempt. It includes unpaced 64-byte and 1,024-byte traffic and 1,024-byte traffic at 100,000 offers/s. All recorded comparisons use reliable direct Queues. Both segmented lanes use 256 KiB extents. The expected benefit is bounded live mappings and heap state as history grows. Index materialization and mapping may affect the send and delivery paths, especially when an extent rotates.

The long cohort compares the two segmented profiles using 262,144 measured 1,024-byte frames and an eight-slot Queue. The actors sample resident memory while the Queue is live. The benchmark streams timing sidecars in bounded batches. It separately times producer reattachment, historical ID lookup, archive capture, and the first replayed record after the timed transfer. Process resident memory and allocated producer files use separate units. File cache managed by the operating system is outside the runtime's mapping and heap budget.
