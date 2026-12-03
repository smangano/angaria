# Receiving recorded messages

Open a `SourceQueueSet` after configuring and activating its input Queues and exact schemas. First operational opening seals the complete catalog. A Task may own several Sources, each with its own consumer state. Step 7.4 adds cancellation and Linux eventfd waiting. [Native format](mapped-format.md)

| `ReceiveResult` alternative | Meaning |
| --- | --- |
| `Delivery` | Default acknowledged mode: a `MessageView` plus its exact processing token. |
| `MessageView` | Explicit acknowledgment-free mode: borrowed header/bytes, no token obligation. |
| `ReceiveTimeout` | This attempt/deadline offered no message. |
| `Error` | Cancellation, a busy Source, or ownership, policy, storage or timeout-argument failure. |
| `DeliveryGap` | A skipped range on an input with AllowLoss. |

Use TOML `acknowledgment = "required"` (default) or `"none"` on a Source or its default policy. [Lesson 15](../examples/primer/15_receive.cpp) demonstrates acknowledged processing; [lesson 16](../examples/primer/16_unacknowledged.cpp) demonstrates acknowledgment-free delivery. Both use direct public APIs and explicit error handling.

In acknowledged mode, repeat receive retains the current pin. `acknowledge(token)` commits processing completion; `release(token)` makes it available again with a fresh token. Successful close releases an outstanding pin, so replacement can redeliver it. Stale tokens reject. A failed close leaves the handle available for retry; its own progress file recovers selected operations.

Transport credit is returned at receipt, independently of acknowledgment. Producers can compare an accepted destination's `_queueSequence` with `QueueWriter::acknowledged_sequence()`, a committed processing lower bound that can lag during consumer interruption. Acknowledgment-free Sources do not offer that processing watermark.

Both modes expose the same `MessageHeader`. `MessageView::copy_message(limit)` preserves the complete observed header, owns its payload and retains exact decoding definitions. The copy outlives the borrowed view, Source, Task, and Session handles. In acknowledgment-free mode the next admitted receive ends the previous borrow, and reopening/replacement can deliver again. Neither credit nor a copied message certifies application processing.

An empty zero-timeout poll performs no Session transaction. A positive timeout uses a monotonic deadline. Spin polls continuously. Linux eventfd parks after an empty check. Call `receive(timeout, stop)` to cancel a wait and use `ReceiveTimeout` to recognize expiration. Negative or unrepresentable durations reject. A shared producer log may contain other Queues' records, passed in bounded scan batches. See [admission and lifecycles](public-runtime-admission.md) for setup, Process/Thread ownership, fork+exec, fixed resources, close, and supported policies.

The [public performance guide](public-runtime-performance.md) reports actual independent-process delivery/ACK latency and completed throughput. The [endpoint wait contract](endpoint-waits.md) covers shutdown, borrowed views and wake recovery. [Lesson 24](primer.md#24-cancel-a-receive-during-shutdown) shows the public receive and close sequence.
