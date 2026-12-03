# Endpoint wait contract

Framework **0.7.4** implements cancelable receive with Spin and Linux `eventfd` waiting. Step 7.5 specifies the planned direct-writer credit wait. [Public receive behavior](public-runtime-admission.md#receiving-and-processing-progress) · [Milestone 7 plan](milestones/milestones-7-10.md#7-bounded-byte-payloads-and-endpoint-waits)

## API and time limits

The public receive overload accepts a stop token.

```cpp
class SourceQueueSet
{
public:
  ReceiveResult receive(std::chrono::nanoseconds timeout, std::stop_token stop);
};
```

The direct-writer overload below is planned for Step 7.5.

```cpp
class QueueWriter
{
public:
  Result<PublicationOutcome> send_wait(PublicationId id, MessageView message,
                                      std::chrono::nanoseconds timeout, std::stop_token stop = {});
};
```

The existing `receive(timeout)` uses the same wait rules with no stop request. `ErrorCode::Cancelled` reports a stop in either operation. Receive expiration returns `ReceiveTimeout`. Send expiration returns `ErrorCode::SendTimeout`. A competing wait or other conflicting operation returns `OperationBusy` as described below. Request stop through a separate `std::stop_source` in the calling process. Ownership rules for Process and Thread Tasks continue to apply to the Angaria handles. [C++ stop tokens and callbacks](https://eel.is/c++draft/thread.stoptoken)

A zero timeout permits one immediate attempt, with a nonblocking check for conflicting synchronization. It may complete a fresh mutation when ready, with no deadline check during that attempt. Stop checks still apply. A positive timeout is converted once to an absolute `steady_clock` deadline on entry, including time spent registering interest or contending for local synchronization. Reject negative or unrepresentable inputs. Check the remaining time before each park, after a wake or interruption, and before starting a fresh transport mutation. Repeated wakes, coalesced notifications and interruptions use the original deadline. Check stop before deadline when both are observed before selecting a fresh result. Recovery or a mutation already in progress can take longer than the wait, and operating-system scheduling can delay return.

## Receive, progress and borrows

Check ownership and argument validity before acquiring an operation reservation on the shared Source state. An admitted receive holds that local reservation until return, including while parked. The reservation prevents another thread from issuing a delivery or clearing the borrow during the wait. Competing receive, acknowledge, release and explicit close calls on the same Source return `OperationBusy` while a receive owns the reservation. A zero-time receive contending with a Source operation also returns `OperationBusy`. The owner shuts down by requesting stop, joining the receive, then closing. Cancellation uses the stop token directly from the other thread. The local operation reservation protects the probe state while receive parks. The stop request uses the token without acquiring Source state.

| State | Rule |
| --- | --- |
| Invalid input, wrong owner, busy Source, or stop already requested before admission | Leave the existing borrow and processing state in place. |
| Admitted acknowledgment-free receive | End the previous borrow at admission. An empty result, timeout or a later cancellation still ends that borrow. Copy the bytes beforehand to keep them. |
| Existing Required pin | Cancellation leaves its token valid. An uncanceled receive can return the same delivery and token without consuming another selection turn. A deadline prevents fresh issuance. |
| Unresolved routing scan | Continue the same bounded decision and its finite producer cuts. Check the deadline and cancellation between probes. A zero-time probe can return `ReceiveTimeout` on a scan yield. |
| Confirmed empty | A positive wait may register interest and sleep after an authoritative recheck. |
| Fresh delivery or gap available | Recheck stop and deadline before a new issuance, credit advance or gap mutation. Once that operation starts, return its actual result or existing uncertainty. Settle previously uncertain operations through the existing recovery rules. |

The internal probe distinguishes **confirmed empty** from **scan continuation**. Only confirmed empty is eligible for a park. A live Source can receive nothing from its first 32-record probe even when an accepted message later in the frozen cut is already available. Retain scan cuts and pending candidates across a yield. Timeout, cancellation and a wake hint do not advance policy turns or consume a retained gap. Acknowledgment and release still use the exact live token. Source progress, AllowLoss and borrow rules come from the [existing selection contract](source-selection-contract.md).

## Direct-writer credit wait

This section specifies the planned Step 7.5 API.

Accept a caller-issued ID. A caller that requires recovery after its producer dies saves or hands off that ID before the send. If the process stops before returning, the replacement uses `Task::publication_status(id)` to resolve the same ID. The wait uses the destination Source's configured backend, Spin or Linux `eventfd`. Start with direct `RecoverFromLog` Queues and either acknowledgment mode. `AllowLoss` has no credit wait and rejects this operation with `UnsupportedPolicy`. Publishing keeps its immediate all-or-partial decision and explicit Partial retry.

Allow one waiting call per Queue across duplicate writer handles. After ownership and request-shape validation, try to reserve the Queue's wait slot. A competing `send_wait` returns `OperationBusy` immediately, before ID resolution. The admitted call owns the slot through return, including while parked. The slot reserves no credit. Ordinary sends can use the Queue while the waiter is parked. Writers and waiters on different Queues of the same Task continue normally. No FIFO order is promised among competing callers. The caller keeps the `MessageView` bytes alive and unchanged through return.

1. After reserving the wait slot, try to enter Task producer serialization. A zero-time attempt that cannot enter immediately returns `OperationBusy`. Positive waits check stop and the original deadline during contention. After acquiring serialization, resolve an existing accepted ID before considering fresh cancellation, credit or capacity. An exact repeat returns the retained outcome, and changed content returns `Conflict`.
2. For an absent ID, check stop and deadline before fresh admission, then recheck that the ID was issued under the current claim. If a later **original** already committed on this Task, return `PublicationSuperseded` for that now-ineligible ID. Issuing a later ID, or appending a retry of an existing original, does not supersede it. Check the fresh schema, payload and permanent log capacity. Report `LogFull` once established, even on a credit-full Queue.
3. Under Task serialization compare the authoritative accepted sequence and the consumer-returned credit against the Queue's capacity. If there is room, prepare acceptance. A zero-time attempt with insufficient credit returns `SendTimeout`. Otherwise release Task and Queue operation locks before registering interest, probing or parking. A wake reserves no credit. Reacquire and repeat the checks before any append. The waiter can use raw acquire loads of returned credit as wake hints outside the lock, with final admission under producer serialization.
4. Make the final stop and deadline decision at the last safely abortable point before publishing the committed tail. After crossing that point, settle consistently and return the actual accepted result or `OutcomeUnknown`. Provisional bytes beyond the committed tail grant no delivery. Keep the same ID for lookup in an uncertain result.

`Cancelled` and `SendTimeout` mean this invocation made no committed append. If it could not enter producer serialization and resolve the ID, these results say nothing about acceptance by another invocation that used the same ID. An ID definitively returned as `PublicationSuperseded` was checked under serialization. An uncanceled waiter still within its deadline observes supersession at its next recheck, even if its Queue receives no credit. The application can issue a new ID for its still-unaccepted work and make another call with the remaining time budget. This step uses fixed retained logs. Milestone 8 defines the outcome boundary after retained history expires. Transport credit advances at the receive credit store, including repair of committed progress after consumer replacement. A producer cannot infer credit from a processing acknowledgment or an event notification. [Current direct publication outcomes](direct-publication.md) · [Current credit contract](recorded-queue.md#send-credit-and-uncertain-results)

## Linux notification resources

Spin checks authoritative state and the stop token without a notification descriptor. Linux `eventfd` adds a kernel wake counter, operated nonblocking and close-on-exec. Step 7.4 has one consumer-owned readiness eventfd for an open Source. All its input producers can signal it. Step 7.5 adds a producer-owned credit eventfd for a reliable Queue with an active credit-wait binding, shared by writer handles for that Queue. A wait with a stop-capable token can lazily create a separate local eventfd and register a callback that writes to it. The callback takes no Angaria locks and performs no endpoint operation. Unregister and finish callbacks before closing their local descriptor. [Linux eventfd](https://man7.org/linux/man-pages/man2/eventfd.2.html)

Linux uses a bounded abstract Unix-domain control exchange for independently launched peers in the same network namespace. A versioned request identifies the Session, Source, Queue, producer Task and notification generation. The Source broker and producer refresh worker run independently of application operations. Discovery checks same-user peer credentials, sealed membership, and live claims on the exact producer log and connection inodes. Those claim checks need a readable `/proc/locks` in a compatible PID namespace. A failed or unavailable claim check leaves the route on the watchdog. The broker passes one descriptor using `SCM_RIGHTS`. The receiver checks that it obtained a nonblocking eventfd with close-on-exec and closes malformed or extra transfers. Descriptor numbers stay in process memory. A producer endpoint caches one duplicate per destination Source and generation, keeping it open through each write. An absent or stale duplicate can prompt asynchronous refresh and a best-effort wake. [Linux Unix-domain sockets and descriptor passing](https://man7.org/linux/man-pages/man7/unix.7.html)

Store a generation and phase in one native 64-bit atomic word per direction in each Queue connection. The low two bits encode inactive (0), idle (1), armed (2) or pending (3). The remaining bits hold the generation. A zero word denotes an unregistered endpoint. A Source arms its input words against one generation for its shared readiness eventfd. A credit waiter arms just its Queue's opposite-direction word. Publisher and credit notifiers use only connections they already map. The exclusive lifetime owner takes a generation above all retained words it is replacing, with checked exhaustion, and publishes it idle after setting up its service. A reopen under the same Task claim also advances the generation. On close or failed setup, retire published registrations without discarding the last generation. Use a generation-checked atomic update to arm, notify or disarm. A stale notifier cannot consume a replacement arm. A duplicate descriptor can outlive its original owner, so descriptor readiness and lifetime are only wake hints.

### Arm, recheck and park

1. With a confirmed empty Source or a credit-full Queue, drain the old counter and arm the relevant current-generation words. Use an acquire-release read-modify-write on each word so the waiter observes notifications ordered before its arm. Recheck authoritative state at a fresh cut or under renewed producer serialization. A scan continuation loops without blocking. Retain the arm through the final recheck and poll. If the wait bypasses poll or when poll returns, compare-exchange matching armed words to idle. Preserve a pending update or a different generation.
2. After committing an accepted route or making increased returned credit visible, notify the relevant generation with an acquire-release update on the same word. This update participates even when the word already records a pending notification. It marks pending and signals the cached eventfd when it observes an armed waiter. A commit seen before the arm is visible at the recheck or in its scan continuation. A matching update after the arm can make the counter readable before poll begins, and the counter stays readable until drained. A concurrent disarm, replacement or deadline may produce a harmless extra wake.
3. Park only after the final recheck. Leave any new counter value unread until after poll returns. Use the earliest of stop readiness, the remaining deadline and a **10 ms watchdog recheck**. The watchdog lets a waiter observe committed data after a peer dies before signaling, and observe renewed credit after the consumer repairs its committed state. It does not manufacture work or credit. Handle interrupted polling with the same deadline. An eventfd write reporting a full counter already has a wake pending. Other live notification failures record diagnostics and leave the authoritative commit intact.

Notify each newly accepting destination on direct send, all-destination or partial Publishing and explicit retry. If several accepting Queues arm the same Source and generation, coalesce their writes after updating their words. Step 7.5 will add credit notifications after returning additional transport credit, including repair. Report descriptor or rendezvous setup failures and retire incomplete Source registrations. A missing peer, a stale duplicate or a failed wake after setup can fall back to the finite watchdog. Broker exchange and refresh run outside producer serialization. The producer uses nonblocking writes, and the parked receive holds only its Source operation reservation. The established Spin path bypasses Linux broker, eventfd and arm-word work.

### Format and exposure

Step 7.4 uses native Session and connection **5.2** with required readiness capability `0x40` (public mask `0x7f`). The aligned Queue connection control word at offset **1024** stores Source readiness. The next 256-byte control region at **1280** stays reserved and zero until Step 7.5, which plans Session and connection **5.3** with the separate producer credit capability `0x80` (public mask `0xff`). Session creation sets the current capabilities. Attachment checks them before recovery or mutable access. Connection binding checks include the sealed wait policy and version. Source progress, producer log, portable records and synchronization revision **2** retain their formats. Recreate development Sessions from older formats.

Use the existing `wait = "eventfd"` Source setting on Linux, with Spin as the default. The capability bits identify layout support. Validate backend availability separately. macOS creates and opens current-format Spin Sessions and rejects an `eventfd` policy with `UnsupportedPolicy`. Step 7.5 uses the sealed Source policy for the writer's wait backend, so it needs no separate configuration key.

The initial public interface exposes waits and cancellation. Applications with several input Queues can wait on their Source and request stop from a shutdown or timer thread. Review representative loops that also require I/O descriptors before adding a public pollable handle. Such a handle needs a defined owner, drain and readiness protocol, and behavior across Source replacement. The internal notifier already serves a protocol and remains internal.

## Qualification plan

| Step | Correctness evidence | Performance evidence |
| --- | --- | --- |
| 7.4 receive | Use independently launched peers and deterministic barriers around publication before arm, during multi-input arm, between final recheck and poll, and while asleep. Verify unfinished finite Source scans, coalescing, direct and All/Partial routes and retry, AllowLoss gaps, Required pins, both borrow modes, zero/deadline behavior, stop races, interrupted polls, descriptor errors and close/reuse races, and stale generations after replacement under the same claim. Kill a producer after commit and before signaling, with no later publication to wake the Source. | Focused idle CPU, stop-to-return, deadline overshoot and wake latency, including the forced watchdog case. On Neo compare Spin, EventFd and matched classic nanomsg IPC with sparse bursts and sustained verified delivery. Cover 64-, 256- and 1,024-byte shapes and representative multi-input fan-in. Qualify portable Spin cancellation and measure its regression control on Mac Studio. |
| 7.5 credit | Fill one-credit and larger Queues in both acknowledgment modes. A parked Queue A waiter must allow Queue B on the same Task to issue and accept a later ID. Test A's superseded result, and separately show that a later issuance without acceptance leaves A eligible. Race an ordinary sender on the same returned credit. Verify `LogFull`, cancel and timeout, the before/after-commit boundary, consumer death around returned credit and repair, and producer death with its input ID saved outside that process. | Compare application retries on `QueueFull` with native wait at the same credit and consumer load, including a one-credit stalled peer and sustained 64-credit delivery. Measure blocked producer CPU, credit-to-accept latency, delivered throughput and delivery/acknowledgment tails. Retain matched ordinary fixed Binary direct and two-route Publishing controls. |

Keep the ordinary unblocked path's absence of new allocation, mapping and administrative gate work as a focused guard. Report verified completed-message throughput separately from delivery and acknowledgment p99, and label the workload, storage and processing guarantees. The expected change is lower idle CPU and prompt event wakeups on Linux with stable established-path costs. Preserve all raw attempts using the [benchmark archive policy](../benchmarks/results/README.md). Add runnable primer examples when the public calls land.
