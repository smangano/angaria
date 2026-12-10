# Step 7.2 bounded-byte qualification

Framework **0.7.2** implements the [bounded-byte payload profile](../../../docs/bounded-byte-payloads.md). An exact schema sets the maximum and the message header carries the actual length. Direct send, Publishing, explicit Partial retry, receive, copy, capture and replay preserve the bytes. A fresh oversized publication returns `PayloadTooLarge` before Queue credit or log state changes. Native 5.1 Sessions use the new schema binding. Create fresh development Sessions.

## Source and correctness

The performance build uses source `b78e277dccbdfc28b8b3e97842b571c7c5693e56` against merged **0.7.1** staging `4c4521732936a5997487101544ded4ad6b33bbb1`. The final strict source `ffd56a43a884f47078379b591da023d5343a228d` adds a test-only GCC initializer correction. The runtime and comparison binaries use the same sources on both commits.

macOS ARM64 and Linux ARM64 each passed **1,218/1,218** strict Release tests with `-Wall -Wextra -Werror` and diagnostics enabled. They cover schema and wire goldens, malformed native bounds, exact repeats, credit and the two acknowledgment modes. The opaque Publishing fault test kills a real producer before and after the commit point and verifies the replacement's exact bytes and outcome. Public tests verify All and Partial under pressure, explicit retry after reopening the producer, archive limits, flat capture and inspection. [Lesson 23](../../../docs/primer.md#23-send-bounded-byte-payloads) shows a 3-byte send, an 8-byte send, a 9-byte rejection, an owning copy and replay.

## Measurement method

Each host uses diagnostics-off Release builds and makes 114 matched attempts across six rotated rounds. The direct study uses a producer and consumer in separate processes, with 8,192 warmup and 65,536 measured messages per attempt. Native runs use 64 Queue credits. The nanomsg 1.3.0 IPC lane uses the existing 131,072-byte socket buffers and the same application payloads, with no retained log or processing acknowledgment. The mixed schedule cycles through 64, 129, 511 and 1,024 actual payload bytes without padding messages to the maximum. Each length contributes 16,384 measured messages per attempt. Linux ARM64 pins the direct producer to CPU 2 and the consumer to CPU 3. Its focused Publishing worker uses CPU 2. macOS ARM64 uses its normal scheduler. Separate constant-width 256-byte cases exercise Binary and OpaqueBytes in the new runtime. Fixed Binary 64-byte cases compare revisions under the same workload. The expected direction for the fixed profile is comparable latency and verified throughput on the same host.

The focused Publishing worker verifies two destination Queues with real credit pressure. Each cycle publishes one fully accepted message and then creates a Partial outcome by leaving one route full. It frees credit and completes that route with a new direct send or with explicit retry of the retained ID. The measurements separate the fully accepted publish call, the initial Partial call, the completion call and the time through verified completion after the initial Partial call. The fixed Binary revision control uses the historical direct-completion cycle. Each attempt has 128 warmup and 4,096 measured cycles. This is a focused operation-cost workload in one worker process.

Delivery p99 measures producer send start to receive. Required ACK p99 extends that interval through the return of the processing acknowledgment. The tables report medians of per-attempt metrics. A paired change is the median change within the rotated rounds. The recorded direct log sizes count committed record bytes from both the warmup and the measured window, excluding the producer file header. The figure reports delivery p99 by actual payload size. [Raw evidence and reconstruction](ARCHIVE.md)

## Results

On Linux ARM64, mixed-length Angaria None completed **445.1k messages/s** with **40.34 µs** delivery p99. The matched nanomsg lane completed **382.8k messages/s** with **24.72 µs** delivery p99. Angaria Required completed **305.3k messages/s**, with **250.32 µs** delivery p99 and **252.14 µs** acknowledgment p99. On macOS ARM64, the mixed None and Required lanes completed **749.2k** and **717.6k messages/s**, with delivery p99 of **30.50 µs** and **189.50 µs**. Its nanomsg lane completed **835.4k messages/s** with **23.50 µs** delivery p99. Both native profiles committed **46,006,272 bytes** per mixed attempt including warmup.

Linux ARM64's fixed 64-byte Required control shows a small consistent cost. The paired throughput median is **−1.13%**, with all six pairs between **−2.33% and −0.68%**. The paired delivery p99 median is **+0.91%**, with pairs between **+0.30% and +1.45%**. macOS ARM64's fixed Required throughput paired median is **−6.8%**, with changes in both directions (**−14.8% to +16.1%**). Its delivery p99 medians are **70.50 µs** and **71.00 µs**. The constant-width 256-byte comparison on 0.7.2 shows bounded-byte paired throughput changes within **0.4%** on Linux ARM64, and **−0.7%** Required and **+2.3%** None on macOS ARM64.

[Archived figure · Mixed direct verified throughput and per-length delivery p99](../HISTORICAL-FIGURES.md#milestone-7-bounded-bytes)

The focused Publishing study times a fully accepted two-route publish separately from the Partial path. On Linux ARM64, median ready-retry call p99 is **3.54 µs** Required and **3.48 µs** None. The corresponding direct-completion call p99 is **3.82 µs** and **3.60 µs**. An explicit retry retains the original ID, time and payload.

### Mixed-length direct delivery

| Host | Mode | Verified throughput (k messages/s) | Delivery p99 (µs) | ACK p99 (µs) | Native committed bytes incl. warmup |
| --- | --- | --- | --- | --- | --- |
| Linux ARM64 | Required | 305.3 | 250.32 | 252.14 | 46,006,272 |
| Linux ARM64 | None | 445.1 | 40.34 | — | 46,006,272 |
| Linux ARM64 | nanomsg | 382.8 | 24.72 | — | — |
| macOS ARM64 | Required | 717.6 | 189.50 | 189.50 | 46,006,272 |
| macOS ARM64 | None | 749.2 | 30.50 | — | 46,006,272 |
| macOS ARM64 | nanomsg | 835.4 | 23.50 | — | — |

### 0.7.1 and 0.7.2 direct delivery

| Host | Mode | 0.7.1 throughput (k messages/s) | 0.7.2 throughput (k messages/s) | Paired throughput change | 0.7.1 delivery p99 (µs) | 0.7.2 delivery p99 (µs) | Paired p99 change |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux ARM64 | Required | 485.1 | 477.8 | -1.1% | 171.68 | 173.74 | +0.9% |
| Linux ARM64 | None | 929.3 | 923.6 | -0.5% | 70.30 | 72.30 | +1.6% |
| macOS ARM64 | Required | 1267.5 | 1191.9 | -6.8% | 70.50 | 71.00 | -0.7% |
| macOS ARM64 | None | 1783.4 | 1732.7 | -2.8% | 25.00 | 25.00 | +0.0% |

### Binary and OpaqueBytes direct delivery

| Host | Mode | Binary throughput (k messages/s) | OpaqueBytes throughput (k messages/s) | Paired throughput change | Binary delivery p99 (µs) | OpaqueBytes delivery p99 (µs) | Paired p99 change |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux ARM64 | Required | 370.6 | 370.9 | +0.3% | 214.60 | 214.24 | -0.2% |
| Linux ARM64 | None | 597.8 | 600.8 | +0.4% | 108.50 | 107.42 | -0.8% |
| macOS ARM64 | Required | 948.5 | 946.8 | -0.7% | 86.00 | 85.50 | +0.0% |
| macOS ARM64 | None | 1038.1 | 1075.5 | +2.3% | 39.50 | 37.50 | -4.9% |

### Mixed-length two-route Publishing

| Host | Mode | Completion after credit | Verified throughput (k cycles/s) | Both-route publish p99 (µs) | Partial publish p99 (µs) | Completion-call p99 (µs) | Verified completion after Partial p99 (µs) |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux ARM64 | Required | Direct completion | 56.5 | 3.56 | 3.76 | 3.82 | 47.06 |
| Linux ARM64 | Required | Explicit retry | 51.7 | 4.22 | 4.02 | 3.54 | 22.78 |
| Linux ARM64 | None | Direct completion | 75.4 | 3.56 | 3.66 | 3.60 | 42.62 |
| Linux ARM64 | None | Explicit retry | 65.7 | 3.92 | 4.02 | 3.48 | 18.48 |
| macOS ARM64 | Required | Direct completion | 136.9 | 1.75 | 1.60 | 1.94 | 38.62 |
| macOS ARM64 | Required | Explicit retry | 130.6 | 1.75 | 1.58 | 1.54 | 8.52 |
| macOS ARM64 | None | Direct completion | 174.5 | 1.77 | 1.52 | 1.92 | 37.19 |
| macOS ARM64 | None | Explicit retry | 154.4 | 1.75 | 1.54 | 1.50 | 6.92 |

### Fixed Binary two-route control

| Host | Mode | 0.7.1 throughput (k cycles/s) | 0.7.2 throughput (k cycles/s) | Paired throughput change | 0.7.1 verified completion p99 (µs) | 0.7.2 verified completion p99 (µs) | Paired p99 change |
| --- | --- | --- | --- | --- | --- | --- | --- |
| Linux ARM64 | Required | 68.2 | 68.6 | -0.8% | 17.40 | 17.68 | +7.8% |
| Linux ARM64 | None | 97.0 | 98.5 | +1.8% | 13.24 | 12.24 | -9.3% |
| macOS ARM64 | Required | 192.1 | 207.7 | +8.6% | 5.73 | 5.75 | +1.0% |
| macOS ARM64 | None | 269.5 | 287.2 | +9.0% | 4.88 | 4.75 | -2.1% |
