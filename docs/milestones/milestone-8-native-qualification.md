# Milestone 8 native qualification

Step **8.6** (framework **0.8.6**) qualifies recorded order traffic and ephemeral telemetry in one Session. It covers return of Queue credit, storage growth and reclamation, and peer replacement. A **segment** is a file holding part of the recording. A **generation** is one live ephemeral Queue mapping. [Milestone 8 plan](milestones-7-10.md#8-ephemeral-queues-isolation-and-recorded-retention) · [Benchmark report](../../benchmarks/results/milestone-8-final-qualification/REPORT.md)

## Supported profiles

| Profile | Delivery and storage | What survives a peer replacement |
| --- | --- | --- |
| Recorded, fixed reservation | A producer Task reserves its configured byte and record budgets. Queues use the admitted recorded delivery and acknowledgment policies. | Committed records are replayable. Recoverable delivery and acknowledgment follow the recorded policy. |
| Recorded, bounded segments | A producer Task allocates segment files as needed within its configured byte and record budgets. A complete encoded record fits in one segment. | Committed records and their references survive rotation and replacement. |
| Recorded, disk-limited | Reliable direct delivery with acknowledgment disabled. Queue credit and the runtime's active mappings have their own bounds. The filesystem governs history growth. | Committed records and retained publication IDs survive until explicit reclamation. Recovery uses the committed tail and the published retention floor. |
| Ephemeral | One direct producer and one dedicated Source with a single input. Use Spin, Strict and acknowledgment disabled. Fixed payload slots and progress live in shared memory. | Replacement retires the old generation. Unread frames can be lost. A stale endpoint receives `QueueReset`. Reopen both endpoints to resume. |

Recorded and ephemeral Queues can share a Session with distinct producer Tasks and separate Sources. The ephemeral profile excludes Publishing, configured recorded loss, and processing acknowledgment. Disk-limited recording also excludes Publishing, configured loss, and required acknowledgment. Start with fresh native Session **5.8** and producer log **3.3** files. [Recorded contract](../producer-log.md) · [Ephemeral contract](../ephemeral-queue.md) · [Configuration](../configuration.md)

## Resource and recovery boundaries

- Separate order and telemetry producers and Sources. Keep the order receiver running during telemetry backpressure. Per-Task byte and record budgets and independent Queue credit isolate those resources. Both paths still compete for host CPU and memory. Recorded Tasks sharing a filesystem also compete for free space. Use a bounded reservation or distinct storage to qualify order progress during filesystem exhaustion. Results cover the topology and resource envelope in the benchmark report. [Producer capacity](../api.md#producer-log-capacity) · [Step 8.1 isolation](../../benchmarks/results/milestone-8-producer-isolation/REPORT.md)
- An ephemeral Queue reserves one page-rounded mapping per live generation. Before page rounding, the bytes are 256 plus the slot count times the maximum payload and 64-byte slot header rounded together to a multiple of 64 bytes. A stale endpoint or a borrow can keep the old mapping alive while a replacement uses a new one. The Session keeps catalog and claim files. The ephemeral Queue keeps no payload log or transport or progress backing file. [Ephemeral Queue resources](../ephemeral-queue.md#close-crash-and-replacement)
- Disk-limited recording bounds its working set independently of history length. Observe mapped memory, process memory, allocated storage and the operating system's file cache separately. A new required segment allocation that runs out of space returns `LogFull`. Committed frames remain readable. Filesystem free-space estimates can change as other processes allocate. [Disk-limited recording](../producer-log.md#disk-limited-recording) · [Step 8.4 qualification](../../benchmarks/results/milestone-8-disk-limited-recording/REPORT.md)
- Only an eligible disk-limited producer with a single reliable direct Queue and acknowledgment disabled can reclaim. Close the recorded Source and release captures and their cursors before reclaiming through returned Queue credit. The caller chooses a sequence and the producer frees whole older extents. Expired IDs report `HistoryUnavailable`. A replacement Source starts at the oldest retained sequence and can redeliver retained records. Reclamation runs synchronously and can interrupt order delivery while its Source is closed. [Retention rules](../producer-log.md#recorded-retention-and-reclamation) · [Step 8.5 qualification](../../benchmarks/results/milestone-8-recorded-retention/REPORT.md)

## Correctness and reproduction

| Gate | What to verify |
| --- | --- |
| Independent producer budgets | [Public capacity tests](../../test/test_public_producer_capacity.cpp) exercise separate occupancies, byte and record exhaustion, and a stalled peer. |
| Live ephemeral exchange and replacement | [Public ephemeral tests](../../test/test_public_ephemeral_queue.cpp) verify the payload bound, full-Queue result, FIFO delivery, borrow lifetime, file absence, and independently launched peers replacing either endpoint. |
| Rotation and a failed append | [Producer segment tests](../../test/test_producer_log_segments.cpp) cover payload and reference integrity across rotation, process death, missing retained files, and restart. The disk-limited cases verify committed history across mapping turnover. |
| Actual filesystem exhaustion | Run `DiskLimitedProducerLog.CapacityLimitedVolumePreservesPublicReceiveReplayAndRetry` separately with `ANGARIA_ISOLATED_DISK_TEST=1` and `TMPDIR` on an otherwise disposable filesystem at most 96 MiB, initially with at least 4 MiB free. The test fills that filesystem and verifies recorded acceptance, receive, replay and exact-ID retry after releasing space. |
| Reclamation and retained replay | [Retention tests](../../test/test_producer_log_segments.cpp) exercise Source and archive protection, a dead reader, and producer termination around floor publication and unlink. Recovery preserves the retained records and continues interrupted cleanup. |
| Recorded orders with ephemeral pressure | The [composed benchmark](../../benchmarks/results/milestone-8-final-qualification/REPORT.md) verifies order progress under telemetry pressure and documents the maintenance intervals and the storage and memory limits exercised. |

Use a strict Release build with `ANGARIA_ENABLE_DIAGNOSTICS=ON` for correctness. Run the full suite. The following selector isolates the related public tests, focused retention experiment and runnable lessons when reproducing the gates.

```sh
ctest --test-dir build --output-on-failure -R '^(PublicProducerCapacity\.|PublicEphemeralQueue\.|ProducerLogSegmentation\.|DiskLimitedProducerLog\.|RecordedRetention\.|recorded_retention_performance$|primer_examples$)'
```

The [primer walkthrough test](../../test/primer_examples.py) exercises lessons 26 through 31 in fresh Sessions. [Lesson 31](../primer.md#31-choose-a-queue-for-orders-and-telemetry) runs a recorded order through its own Source while the ephemeral Queue is full, then replays the order from an archive after the endpoints close. The example uses the public API. It demonstrates independent Queue progress in one process. The process tests above exercise crash and replacement with independent executables.

## Performance evidence

The [benchmark report](../../benchmarks/results/milestone-8-final-qualification/REPORT.md) records the exact macOS ARM64 and Linux ARM64 builds, same-host controls, workload settings, completed throughput, delivery latency, storage and memory observations, and transition pauses. It links the original attempts and validation results through the [archive](../../benchmarks/results/milestone-8-final-qualification/ARCHIVE.md). Regular hosted functional qualification covers Linux x86_64, Linux ARM64 and macOS ARM64. Hosted macOS x86_64 qualification is request-only.
