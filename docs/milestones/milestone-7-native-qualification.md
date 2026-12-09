# Milestone 7 native qualification

Step **7.6** (framework **0.7.6**) qualifies bounded byte payloads, cancelable receive and bounded producer credit waits together. Transport credit is the number of new messages a reliable Queue can accept before its consumer returns room by receiving. Processing acknowledgment certifies work at the Source. The [Milestone 7 plan](milestones-7-10.md#7-bounded-byte-payloads-and-endpoint-waits) describes the sequence that introduced these features.

## Supported platform and policy combinations

| Native platform | Spin | EventFd |
| --- | --- | --- |
| Linux x86_64 and ARM64 | Default. The caller repeatedly checks for messages or credit. | Select `wait = "eventfd"` on the Source. A receive can sleep on an empty Source and a reliable direct writer can sleep on a full input Queue. |
| macOS ARM64 | Default. Receive and reliable direct-writer waits use the same deadlines and stop tokens. | Configuration returns `UnsupportedPolicy`. |
| macOS x86_64 | Spin is the portable backend. Hosted qualification for this target is request-only. | Configuration returns `UnsupportedPolicy`. |

The wait backend belongs to the Source and applies to all of its reliable direct inputs. TOML and the C++ Registry use the same admission rules. Regular hosted qualification covers Linux x86_64, Linux ARM64 and macOS ARM64. Local performance evidence uses macOS ARM64 and Linux ARM64, the Linux ARM64 host. [Configuration](../configuration.md) · [Endpoint wait contract](../endpoint-waits.md)

| Recorded operation | Delivery and acknowledgment | Wait behavior |
| --- | --- | --- |
| Direct `QueueWriter` with `RecoverFromLog` | Required or None. Both retain accepted records. | `send` reports lack of credit immediately. `send_wait` uses a caller-issued publication ID, a timeout and an optional stop token. |
| Direct `QueueWriter` with `AllowLoss` | Required or None. The Source uses the Queue capacity as a freshness window and can report a gap for stale sequences. Accepted bytes remain replayable. | Immediate send bypasses credit. `send_wait` returns `UnsupportedPolicy`. |
| Publishing Queue Set | All or Partial acceptance. Destinations follow their own Source acknowledgment and Queue delivery policies. | Publish and explicit Partial retry make immediate credit decisions. Each accepted route can wake its EventFd Source. |
| `SourceQueueSet` with one or more inputs | Required or None. RoundRobin, Strict, Fair and WeightedRandom work with reliable inputs, loss-enabled inputs or a mixture. | `receive(timeout, stop)` can wait using the Source backend. A selected Required delivery has a processing token. None returns a borrowed message view. |

Each row supports exact-size Binary and bounded opaque byte schemas through the same sealed catalog. A bounded schema accepts zero through its configured maximum. The actual byte span is retained and exposed by receive, copy, capture and replay. A fresh oversized send returns `PayloadTooLarge`. A retained ID with changed content or length returns `Conflict`. [Bounded byte profile](../bounded-byte-payloads.md) · [Public runtime admission](../public-runtime-admission.md#implemented-profile)

## Operating assumptions and bounds

- Native messaging uses files on one coherent host. Linux notification discovery uses local Unix-domain sockets, same-user peer credentials and a shared network namespace. It checks live claims through a readable `/proc/locks` in a compatible PID namespace. Unavailable discovery can leave a route using the watchdog. [Notification resources](../endpoint-waits.md#linux-notification-resources)
- Notifications are hints to check committed deliveries or returned credit. The waiter registers interest and rechecks authoritative state before sleeping. The Linux watchdog rechecks at 10 ms when a signal is missed. Scheduling, recovery and an operation already past its last cancellation point can delay the return beyond the requested wait. The runtime uses the original monotonic deadline across wakes. [Arm, recheck and park](../endpoint-waits.md#arm-recheck-and-park) · [API and time limits](../endpoint-waits.md#api-and-time-limits)
- One receive owns a Source at a time. One credit wait owns a Queue's wait slot across duplicate writer handles. A parked writer releases producer Task serialization, allowing writers on other Queues to continue. A later original acceptance on that Task can supersede an older unaccepted ID. [Receive and borrow rules](../endpoint-waits.md#receive-progress-and-borrows) · [Credit and outcome rules](../endpoint-waits.md#direct-writer-credit-wait)
- Save the publication ID outside the producer process when replacement must resolve acceptance. `SendTimeout` and `Cancelled` mean this invocation committed no append. A concurrent caller can still resolve or accept the same ID. After `OutcomeUnknown` or loss of the sender, use the saved ID with `Task::publication_status`. A replacement consumer can reissue an unresolved Required delivery. With None and `RecoverFromLog`, delivery can repeat from the beginning. [Direct publication outcomes](../direct-publication.md) · [Source recovery](../source-selection-contract.md#authoritative-state-and-recovery)
- Queue credit counts messages. Each producer log has separate, fixed byte and record reservations. Returned credit and acknowledgments leave accepted records in the log, so a full log can stop fresh writes even when Queue credit is available. Capture and inspection apply their own budgets. [Recorded Queue storage](../recorded-queue.md) · [Capture and inspection](../capture-inspection.md)

Step 7.6 used native Session and connection format **5.3**, Source progress format **3.0** and synchronization revision **2**. Use the [current format compatibility contract](../endpoint-waits.md#format-and-exposure) when creating fresh Sessions on later framework versions.

## Correctness and runnable examples

| Scenario | Evidence |
| --- | --- |
| Exact bytes and bounds | [Public bounded-byte tests](../../test/test_public_bounded_bytes.cpp) check lengths on either side of record alignment, oversize input, same-ID conflicts, both acknowledgment modes and exact replay. |
| Both wait directions and peer replacement | [Composed wait test](../../test/test_public_credit_wait.cpp) fills one credit with opaque data, checks timeout and cancellation, then allows an independent consumer to return credit. It terminates that consumer and checks the replacement’s replay, empty receive cancellation and delivery of a subsequent send. Test-only synchronization controls the phase boundaries. |
| Linux wakeup and recovery | [Receive EventFd tests](../../test/test_public_eventfd.cpp) exercise arm/recheck, multi-input notifications, lost signals, cancellation and Source replacement. [Credit EventFd tests](../../test/test_public_credit_eventfd.cpp) exercise actual reverse wakes, live claim checks, duplicate writer handles and the separation of credit from processing acknowledgment. |
| Exact retained ID and full credit | [Recorded Queue tests](../../test/test_recorded_queue.cpp) verify that repeating an older accepted ID leaves the newest accepted sequence intact and a full Queue still reports full. [Public producer-wait tests](../../test/test_public_credit_wait.cpp) cover cancellation at commit, uncertain outcomes, supersession and another Queue's progress. |

The [primer walkthrough test](../../test/primer_examples.py) checks output from [lesson 23 on bounded bytes](../primer.md#23-send-bounded-byte-payloads), [lesson 24 on receiver shutdown](../primer.md#24-cancel-a-receive-during-shutdown) and [lesson 25 on producer credit](../primer.md#25-wait-for-room-in-a-full-queue). The wait lessons run Spin on macOS and both Spin and EventFd on Linux. Each run uses a separate development Session.

## Performance evidence

The native qualification measures stalled one-credit, burst, long-stream and high-credit delivery at 64-, 256- and 1,024-byte payload sizes. It includes empty-receiver and full-Queue producer CPU and cancellation probes. Same-host revision pairs use the same workload. Immediate direct and two-route Publishing controls include classical nanomsg IPC and label acknowledgment, verified throughput, delivery p99 and acknowledgment p99 separately. The supported matrix describes admitted behavior. The report identifies the measured subset, the bounds of each run and the archived raw evidence. [Step 7.6 benchmark report](../../benchmarks/results/milestone-7-native-qualification/REPORT.md)
