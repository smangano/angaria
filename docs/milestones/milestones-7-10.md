# Review plan for Milestones 7–10

Milestone 6 established recorded Publishing and the [five-process trading simulation](../primer.md#22-run-a-five-process-trading-simulation). The next review units are proposed work. Each implementation step has a correctness gate and a focused cost check or a matched end-to-end comparison. The [roadmap](../../ROADMAP.md) governs versioning and integration.

## 7 Bounded byte payloads and endpoint waits

Staging branch `milestone-7` starts from the [roadmap merge on `main`](https://github.com/smangano/angaria/pull/94). Step PRs target `milestone-7`. The completion PR targets `main`.

| Step | Review unit | Deliverable and exit condition |
| --- | --- | --- |
| 7.1 | Bounded byte contract | Framework **0.7.1** specifies [schema identity, payload bounds, versioned layouts, admission, retry and replay](../bounded-byte-payloads.md). |
| 7.2 | Bounded bytes | Admit opaque bytes under a configured schema maximum through public and TOML setup. Preserve exact length and content across direct and set publication, Partial retry, both receive modes, owning copies, capture, export and replay. Run the contract's correctness and performance gates and add the runnable primer lesson. |
| 7.3 | Wait contract | Framework **0.7.3** specifies [receive and producer credit waits](../endpoint-waits.md), including cancellation, borrow lifetimes, Linux notifications and retained-ID resolution. |
| 7.4 | Cancelable receive | Framework **0.7.4** implements Spin cancellation and Linux `eventfd` for independently launched peers, with generation-aware discovery and cleanup. [Primer shutdown lesson](../primer.md#24-cancel-a-receive-during-shutdown) · [Mac Studio and Neo qualification](../../benchmarks/results/milestone-7-endpoint-waits/REPORT.md) |
| 7.5 | Bounded credit wait | Framework **0.7.5** implements cancelable reliable direct-writer waits for transport credit with retained-ID resolution. [Runnable credit lesson](../primer.md#25-wait-for-room-in-a-full-queue) |
| 7.6 | Native qualification | Exercise both directions of backpressure and publish a supported policy and platform matrix. Qualify the runnable primer lessons for bounded bytes, cancellation and credit exhaustion. |

**Payload boundary.** Define empty-payload behavior and reject oversize input with a typed result before appending or advancing any Queue. Exercise binary zeros, lengths at alignment boundaries, the configured maximum and one byte over it. A repeated accepted ID must distinguish equal prefixes with different lengths and compare all meaningful bytes. Validate malformed length metadata before reading or allocating. Keep fixed-size Binary behavior and measurements as controls. Configure transport and archive limits independently. The current 1 MiB archive default is for a complete encoded record, including its header and destination metadata. [Current admission](../public-runtime-admission.md) · [Archive limits](../../include/angaria/log.h)

**Wait protocol.** Readiness and credit come from the authoritative committed state. A wake is a hint to recheck it. Register interest and recheck before sleeping. Handle coalescing, a dead peer after commit and before notification, unresolved Source scans, stale notification generations and real process replacement. Trigger cancellation from outside the blocked operation and preserve processing-token rules. Exposing a public pollable handle requires an ownership and readiness contract for the application event loops that need one. [Endpoint wait contract](../endpoint-waits.md)

**Credit and outcomes.** The producer releases Task-level writer and issuer serialization before parking. The caller supplies the publication ID so it can be saved before the call and looked up after a restart. A later acceptance can supersede an absent ID and returns an explicit result when the waiter rechecks. Distinguish a pre-commit timeout or cancellation of this invocation from an accepted or uncertain outcome. [Credit-wait rules](../endpoint-waits.md#direct-writer-credit-wait)

Measure receive and writer CPU while idle or credit-blocked, wakeup and cancellation latency, verified throughput, and delivery and acknowledgment tails. Keep no-wait direct and fan-out controls. Use matched 64-, 256- and 1,024-byte or workload-representative lengths and include a long stream, slow peer and high-credit case. Qualify Linux `eventfd` and Spin. Use the portable deadline and cancellation contract with Spin on macOS.

## 8 Ephemeral Queues, isolation and recorded retention

| Review unit | Deliverable and exit condition |
| --- | --- |
| Isolation and usage baseline | On the current fixed-log runtime, split orders and telemetry into separate producer Tasks. Measure independent progress using the current per-producer reservations. Add per-Task byte and record budget settings and publish used, reserved and remaining capacity early enough to act before `LogFull`. Verify isolation during a telemetry burst, blocked consumer and peer replacement. |
| Ephemeral transport | Add the opt-in shared-memory profile for direct sends and dedicated acknowledgment-free Sources. Qualify independent attachment, bounded memory, full-Queue results, borrowing, peer replacement, and absence of Queue backing files. |
| Recorded segmentation | Add bounded segment growth, stable references, attachment, rotation, and recovery from partial creation or filesystem exhaustion. Qualify the fixed and segmented recorded profiles. |
| Retention and reclamation | Define retention and expiry, protect outstanding references and obligations, and measure reclaimed space during sustained use and restart. Expose retained replay and outcome-lookup ranges and expiry results. |
| Composed qualification | Run recorded order traffic while flooding an ephemeral telemetry path and while exercising recorded retention. Publish the tested resource envelope, reproducible failure scenarios, and a primer example for choosing a profile. |

**Ephemeral lifetime.** Keep Queue payloads, ring state and delivery progress in bounded shared memory. Create no payload log, Queue backing file or Queue progress file. Keep ephemeral send identities and outcomes within the live transport. The Registry may still persist topology and resource identities. Admit fixed topology, one producer and one consumer per Queue, and separate ephemeral and recorded Sources initially. Define how independently launched processes find and authenticate the current resource, who owns cleanup, and what happens when either peer closes, crashes or is replaced. Use a generation to distinguish a live Queue instance from a replacement. Specify what conditions preserve that instance, when unread data may be lost, and how handles and waiters observe a reset or disconnect.

**Ephemeral delivery.** Preserve first-in-first-out order among accepted messages in a live generation. Bound both messages and bytes, account for slot overhead, and return an explicit full result or use the bounded credit wait. Preserve unread bytes when the Queue is full. A borrowed view must keep its bytes valid until the borrow ends, even when the producer is trying to reuse the slot. Define live acceptance, safe retries and any bounded status window. Once the generation or status window is gone, an unavailable outcome must be distinct from a known rejection. Replay and archival history are available only for recorded payloads. Reject combinations outside the initial profile at admission, including Required acknowledgment, recorded recovery policies and Publishing. Review the acceptance and failure semantics of ephemeral and mixed-profile Publishing separately.

**Order-path isolation.** Separate capacity and serialization at each affected stage. In particular, exercise independent Sources or workers where a single held borrow or blocked event loop could stop both paths. Verify that an order producer and consumer still complete work under the stated CPU, memory, credit and storage envelope. Include a bound or explicit reservation for shared storage and qualify the difference between a peer restart and loss of a process that hosts both paths. Evaluate a daily Session cutover as a bounded pilot once the operating window, peak log use, handoff time and replay obligations are measured.

**Recorded retention.** Returning Queue credit, acknowledging processing or skipping an allowed-loss delivery leaves accepted bytes in the recorded profile until the retention contract permits reclamation. Protect borrowed payloads, captured replay cuts, unresolved destination obligations and original records needed by retries or retained outcomes. A record shared by several destinations stays live while any protection applies. Distinguish an unavailable outcome outside the retained lookup range from a known unaccepted ID within it. Keep allocation and reclaim work scoped to its owner and preserve the established path's independence from the Session administrative gate. [Current recorded behavior](../public-runtime-admission.md) · [Publishing recovery and replay](../publishing-contract.md#commit-authority-routing-and-replay)

Track verified completed messages and publications, delivery p99, memory and log high-water marks, reset and rejection counts, allocation stalls and segment transition pauses. Compare with the same-host Milestone 6 recorded controls and matched nanomsg. Label storage, replay and processing guarantees so the profile costs can be interpreted correctly. Run Mac Studio and Neo locally and qualify the supported hosted targets.

## 9 Structured Fields, pools and serialization

Complete the planned Field families, fixed homogeneous arrays, tuples, repeating groups, symbols, configurable UTF-8 string pools, constraints and units. Specify nested representations and stable pool-reference lifetimes under recorded retention. Keep the CSV, JSON, XML and text serializers for schema-defined data. Applications can continue to send opaque, pre-encoded bytes using the Milestone 7 profile.

Gate the milestone on schema-driven inspection, valid and invalid round trips, constraint enforcement, pool exhaustion and reclamation, and compatibility with the qualified delivery profiles. Measure encode, decode, and pool costs and guard existing exact-size and bounded-byte messaging. Update the primer with a runnable nested-schema walkthrough.

## 10 Tools and release qualification

Expose the supported policy matrix, live ownership, Queue pressure, per-Task usage, retained ranges and the availability of replay through operator tools. Complete recorded replay with explicit identity and ordering rules, and qualify the YAML, JSON and XML converters against the common TOML loader. Expand the five-process walkthrough to demonstrate shutdown, capacity alerts, recorded order recovery and bounded ephemeral traffic.

Before 1.0, qualify the documented combinations on the supported x86-64 and ARM64 targets under bursts, blocked peers, restart, resource exhaustion and log retention. Publish the tested configuration and operating envelope alongside latency, throughput, CPU, memory and storage results. Use the [benchmark archive policy](../../benchmarks/results/README.md) for retained evidence.

## Decisions to revisit after qualification

Use predeclared topology and application-side dispatch initially. Additional logical workers inside an existing process can share a predeclared endpoint and dispatch through the application. If a workload needs dynamic admission of independent Tasks, review identity, ownership and disposition of pending messages on slot reuse before adding live registration. Revisit native subscription filtering when a workload demonstrates a functional gap or measured cost in application dispatch. Keep service-level heartbeats where responsiveness matters. A Task claim establishes live ownership. A health probe can exercise the application path it needs to monitor.
