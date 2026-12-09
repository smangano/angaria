# Public recorded runtime

Framework **0.5.8**, milestone step **5.7**, qualifies the public multi-input runtime and its multi-process example. Configured allowed loss was added in step 5.6. Framework **0.6.3** adds `PublishingQueueSet` for all-destination acceptance. Framework **0.6.4** adds partial acceptance, and **0.6.5** adds explicit retry of retained partial publications. Normal ID issuance, send, publish, retry, acceptance lookup, receive, acknowledgment, and release acquire no Session administrative gate.

## Setup and admission

An **admitted connection** is an Active Queue/Source whose complete immutable catalog and native resources have passed the current runtime's checks. Finish registering Tasks, Fields, exact schemas, Queues, and Source memberships, then activate the topology before opening messaging handles or issuing the first publication ID. Metadata activation describes the configured topology; operational admission also checks its executable policy and schema requirements.

The first valid endpoint opening or ID issuance seals the Registry. A **catalog seal** records the final definition revision in the Session; later registration, adoption, assignment, or activation changes return `InvalidState`. Prepare all outgoing Queues and all schema versions together. Invalid/unknown/wrong-owner openings and unsealed status/archive queries do not seal setup or create message resources. File-based creation completes registration and activation before returning; the same admission boundary applies afterward.

Bootstrap occurs under the administrative gate. It reserves the producer logs and connection/progress files before committing the seal through the administrative journal. A failed unpublished bootstrap can be rebuilt; after the seal commits, reopening never deletes or recreates these resources. Independent processes obtain the same catalog from validated native definitions, including exact schema definition references. Applications cannot supply their own snapshot as transport authority.

## Implemented profile

| Facility | Current behavior |
| --- | --- |
| Producer ownership | One Task-owned log and ID issuer shared by outgoing Queue writers and Publishing sets, including duplicate handles. |
| Publishing | An Active set uses all-destination or partial acceptance. Each destination keeps independent Queue credit and processing progress. |
| Schemas | One sealed binding per exact schema. `MessageHeader::_schema` selects fixed Binary or a bounded byte schema with a declared format. [Payload profiles](bounded-byte-payloads.md) |
| Tasks | Process Tasks and Thread Tasks with their live parent Process claims. Handles retain the required claims. |
| Source inputs | One or several Active input Queues per Source, bounded by configured memberships; independent cursors and one shared progress owner. |
| Delivery | Default `recover_from_log` preserves outstanding delivery. Configured `allow_loss` skips stale, unprotected sequences through explicit `DeliveryGap` results. Accepted messages remain replayable while retained. |
| Processing | `required` acknowledgment by default; explicit `none` returns a `MessageView` without a processing token. |
| Storage/wait | Two-plane native storage. Cancelable receive with Spin on Linux and macOS, or `eventfd` on Linux. |
| Selection | Plain `round_robin` gives ready inputs equal turns. Default `strict` chooses the highest priority. `fair` chooses the highest ready priority with a remaining message allowance. Both ranked policies rotate equal-priority ties. `weighted_random` draws among ready inputs using priorities as weights. |
| Credit waiting | Direct reliable writers can wait for returned credit using Spin or Linux `eventfd`. |
| Producer storage | Fixed, bounded segmented, or opt-in disk-limited segmented recording. A disk-limited producer with one reliable unacknowledged direct Queue supports [explicit reclamation](#manual-reclamation). |

A Task can have many outgoing Queues and send multiple registered schema types or versions. The [Source contract](source-selection-contract.md) specifies readiness, Fair rounds and all four implemented selection policies.

## Sending and acceptance

Call `next_publication_id()`, then `writer.send(id, view)`. The owning overload returns `PublicationOutcome`; the buffered overload writes into caller-owned `DestinationOutcome` storage and avoids result-vector allocation. Both report acceptance, separately from processing completion.

`Accepted` includes an exact destination `_queueSequence`. `QueueFull` is a known rejection in that destination's `_reason` with no `_queueSequence`. Retry after receiving returns credit. `LogFull` separately reports exhausted producer recording bytes or publication capacity. Looking up a retained accepted ID returns its original destination and sequence across producer replacement. Repeating that ID with different meaningful input is a conflict.

IDs accepted by one Task advance in increasing order across its Queues. Accepting a later ID retires earlier still-unaccepted IDs. Multiple threads sharing a Process Task must coordinate an ID/send/retry sequence when they require that ordering. The runtime serializes individual operations. Separate Thread Tasks provide independent issuers and logs. An accepted retry resolves its original result while the record is retained.

The Session's `max_log_bytes` bounds administrative Registry and journal storage. Bounded producer logs inherit defaults from `producer_log_bytes` and `producer_log_publications` or use per-Task overrides. Setting `producer_log_segment_bytes` reserves segments as needed. Setting `producer_log_disk_limited` with a segment size opts a Task into filesystem-limited growth of its payload and disk index. Live memory stays bounded by the configured segment geometry and topology. File allocation can return `LogFull`; accepted bytes remain available after credit returns. Tasks without outgoing Queues use a minimal ID-only log. [Producer configuration](configuration.md#tasks) · [Capacity API](api.md#producer-log-capacity)

Call `QueueWriter::send_wait(id, message, timeout, stop)` for a bounded wait on a reliable direct Queue. The waiter leaves other Queue writers on the same producer Task free to progress. An accepted repeat resolves the original ID. A later original acceptance can retire an earlier absent ID, returning `PublicationSuperseded` when the waiter rechecks. Preserve the caller's ID to resolve a post-commit `OutcomeUnknown` after replacement. [Wait contract](endpoint-waits.md#direct-writer-credit-wait) · [Primer lesson 25](primer.md#25-wait-for-room-in-a-full-queue)

### All-destination Publishing

Open an Active set as its producer Task, then call `publish` with an ID from that Task and one message. The result describes every destination in its sealed membership order. A full recover-from-log destination returns `QueueFull`. Other eligible destinations report `AcceptanceAborted` because the whole set rejects. No Queue advances and the producer appends no record on this known rejection. If all destinations are eligible and quota remains, one producer-log commit accepts the payload and advances each destination's own Queue sequence. `publication_status` can resolve the accepted ID and recover all its original outcomes.

### Partial Publishing

With `partial`, a full recover-from-log Queue reports `QueueFull` while eligible destinations can accept. AllowLoss routes remain eligible with no transport credit check. If any destination accepts, the log commits one payload and a complete ordered result. The accepted rows get Queue sequences. If every Queue is full, the attempt returns `Rejected` without a log append. Use `retry(id, subset, outcomes)` with a retained ID to extend acceptance after credit returns. Each newly accepting Queue gets its next sequence. Lookup and an identical repeat of `publish` return cumulative outcomes. The original payload and publication time remain available after producer replacement.

The producer's [required log features](producer-log-format.md#producer-file-prefix) advertise the policies in its Active sets. Acceptance and replay use the recorded Publishing revision and ordered outcomes. Queue-filtered replay selects accepted rows for that Queue while returning the full snapshot. Each consumer receives and acknowledges independently. [Publishing contract](publishing-contract.md) · [Primer lesson 21](primer.md#21-publish-one-message-to-two-independent-consumers)

## Manual reclamation

Step **8.5** adds producer-owned reclamation for a disk-limited Task with exactly one reliable direct Queue and a Source using `AcknowledgmentMode::None`. The writer can query the retained range or request expiry through an inclusive Queue sequence whose credit has already returned. The runtime removes complete payload and index extents before the retained range and keeps the newest record's extent. Each affected Source, archive, and surviving archive cursor protects this producer while open. Reclamation returns `OwnershipBusy` when a reader holds that protection.

Surviving records keep their original publication IDs and Queue sequence numbers. A reopened Source and a new archive start at the retained floor. Lookups and retransmissions using an ID before the oldest surviving publication return `HistoryUnavailable`. This is an unavailable outcome. A missing ID within the retained lookup range can still be identified as unaccepted. [Public API](api.md#recorded-retention) · [Producer log contract](producer-log.md#disk-limited-recording)

## Receiving and processing progress

An acknowledged Source owns one active pin across all its inputs and returns `Delivery`, with `_message` and an exact `_token`. Repeated receive keeps its pin; `acknowledge(token)` commits processing completion, while `release(token)` permits redelivery with a fresh token. Release preserves that Queue's protected Pending head, but the next scheduling decision may select a different input. Close releases an outstanding pin. Old tokens fail after release, successful close/reopen, or Task replacement. A failed close keeps the live handle available for retry; recovery of selected progress remains consumer-owned. Explicit calls on a Thread Source from another thread reject without changing its pin. Final-handle destruction within the owning process may release that pin and relinquishes its local reservation and native ownership, even on another thread; it never acknowledges processing, so the next authoritative opener can recover and redeliver the message.

An acknowledgment-free Source returns `MessageView`. The next admitted receive ends the preceding borrow, including when it finds no message or is canceled after admission. Replacement/reopening can deliver an unacknowledged message again. Both receive forms expose the same `MessageHeader`. `copy_message()` owns its bytes and preserves the complete observed header and exact decoding context after handles close.

Transport credit is returned at receipt, independently of processing acknowledgment. A producer can query `QueueWriter::acknowledged_sequence()` and compare its **committed lower bound** with an accepted destination sequence. It can lag after an interrupted consumer until that consumer recovers; it never certifies an uncommitted acknowledgment. The query is unsupported for acknowledgment-free Sources. It is not an automatic producer-blocking round trip per send.

`receive(timeout, stop)` returns `Cancelled` for a stop request and `ReceiveTimeout` when no result arrives within the wait budget. An overlapping operation can return `OperationBusy`. Request stop from the shutdown thread, join the waiter and then close its Source. Zero duration permits one immediate attempt. Positive waits use a monotonic deadline with either Spin or the Linux `eventfd` backend. Both reject negative and unrepresentable timeouts.

A selection decision freezes one committed-tail cut per distinct producer. A probe examines at most 32 records across the Source. A shared producer stream can require several such probes to pass records for other Queues. Incomplete decisions and candidates survive scan yields. Linux `eventfd` parks only after a complete empty probe, arming the input connections and rechecking committed state. [Endpoint wait contract](endpoint-waits.md) · [Primer lesson 24](primer.md#24-cancel-a-receive-during-shutdown)

## Configured allowed loss

Set a Queue's `delivery = "allow_loss"` in TOML, or `QueueDescriptor::_delivery = DeliveryPolicy::AllowLoss` through the Registry. A Source may mix loss-enabled and default recover-from-log Queues under any implemented selection policy and either acknowledgment mode. On a loss-enabled Queue, ring capacity K is a freshness window. Sending bypasses Queue credit, retains normal recording and can still reject `LogFull`; the producer never chooses the consumer's gaps.

At a fixed producer cut, the consumer discovers that Queue's last accepted sequence A. Unprotected sequences older than `max(1, A - K + 1)` can be skipped. It returns an exact `DeliveryGap{queue, first, last}` and protects the next message as a resume anchor. Loss reads immutable log records; neither side publishes or reads reused ring descriptors for this binding. Both tail discovery and anchor positioning share the Source's 32-record probe bound; incomplete freshness is Unknown, not empty.

A gap spends no selection turn, Fair budget or random draw. A Source can report it again after reopening until a later successful receive-result commit settles its notification. Applications handle the Queue/range identity idempotently. A protected anchor or issued Required delivery survives newer arrivals, release and replacement; it cannot be skipped before its required delivery/resolution. Other inputs can still win their normal policy turns.

Skipped work resolves delivery while leaving processing uncertified. Required mode can acknowledge later exact tokens, but `acknowledged_sequence()` remains a conservative contiguous processed prefix and cannot cross the first skipped sequence. None returns no processing token. The committed loss floor survives reopening. A reliable None Source instead replays from its producer's first retained Queue sequence. Credit, acknowledgment, and loss progress leave recorded bytes available for replay until eligible reclamation.

Progress images, gap rows and follow-up generation reservations are bounded and preallocated, including in None mode. Ordinary None delivery remains free of per-message progress images; it commits an image only to record a gap or settle a pending loss notification/anchor. Storage format details and interruption behavior are in the [Source progress contract](recorded-acknowledged-progress.md), and [lesson 20](../examples/primer/20_allowed_loss.cpp) is a runnable public example.

## Lifecycle and the critical path

Attachment and binding validate native resources, ownership, parent claims, versions and the sealed catalog. Established operations check their retained local Process or Thread ownership before entering local serialization. The producer data owner and consumer progress owner retain native lifetime claims. The Task's producer mutex serializes its own issuer and writers. Each Source has its own operation reservation, independent of other Tasks and disjoint connections.

Angaria validates its native files at binding and owns their creation and removal. Manual reclamation unlinks eligible extents under their producer's guard. Established operations use the retained native owners and checked catalog, avoiding repeated pathname checks or Session recovery on each message. A forked child must exec before attaching a fresh Session. A Thread Task retains its parent, and attachment of a replacement checks the real native claims. Public liveness checks use native ownership and parent incarnation.

Process interruption on a running coherent host is the recovery scope. This runtime makes no synchronous disk-flush or power-loss durability promise. Preallocated files still incur mapped-page first-touch faults and background writeback; absence of explicit per-message file calls does not eliminate those costs.

## Replay, export, and inspection

Include `angaria/log.h`. `LogArchive::capture_live(session, limits)` freezes the retained range through an acquired committed cut for each producer. `publications(filter)` returns a `LogCursor`. `read_next()` returns an owning `LogRecord`, and `rewind()` repeats that captured input. Each cursor retains its archive's reclamation guards for eligible producers. Later appends are outside the cut. Producer and schema filters emit each original once with its cumulative outcomes at the cut. A Queue filter walks that Queue's accepted sequences, including later retries of older IDs. Producers are enumerated in Task ID order independently of consumer execution order.

The archive retains exact schema definitions; copied records and their decoding context outlive the cursor and Task handles. `catalog()` supplies the captured definitions. `inspect(stream)` renders accepted-destination context and exact schema-aware Field names/types/values through MessageInspector. ArchiveLimits `_maxTextBytes` defaults to a 16 MiB aggregate output budget including summary/complete record units; capacity rejection leaves a complete prefix, while I/O can leave a partial final unit. Inspector catalog retention uses its separate default 16 MiB bound; `export_capture(stream)` writes the existing flat `MessageCaptureWriter` format. That flat stream needs the matching retained catalog for later schema-aware inspection. It is not a self-contained catalog/progress bundle. Receipt snapshots, portable catalog bundles, and optional exact execution traces remain in the [full interface direction](public-interface.md).

[Primer lesson 18](../examples/primer/18_log_replay.cpp) shows public replay and export after a messaging lesson. `angaria_inspect SESSION_DIRECTORY CAPTURE_FILE` inspects the exported records through the matching current Registry. Ordinary Session attachment may perform administrative recovery; it is not a physically read-only or foreign-ABI opener.

## Verification and measurement

Public teaching tests qualify both modes, shared Task logs, exact schema versions, duplicate writers, Queue credit/processing distinctions, Thread/parent ownership, close/stale tokens, invalid-operation side effects, actual held-gate communication, and fork+exec/SIGKILL replacement. The existing producer-log, descriptor, progress, crash, replay, and connection-independence suites remain current core qualification. Old Session-message-journal/receipt tests and their runtime have been retired together.

The focused public performance test measures ID/send/status/receive/selected-ACK cycles and guards buffered operations against allocation, Session gate acquisition, metadata reconstruction, mapping, native reads/stats, and file growth. Ordinary CI reports its timings without a wall-clock pass threshold. The [public performance comparison](public-runtime-performance.md) uses actual public Session/Task/endpoints in independent processes against nanomsg. Its latency/throughput figures are separate from same-process unit costs and from the prior private-binding baseline.

Native public Sessions use **format 5.13**, producer log format **3.3**, required-feature mask **0xff**, and synchronization revision **2**. Use matching programs, libraries and fresh Sessions. Earlier development formats reject before recovery. Historical experiments and measurements are reproduced from their pinned revisions.

## Source progress and scheduling lifetime

All inputs bind one Source progress-3.0 file. Required mode commits a single global pin and the selected input/priority-group/receipt after-state in a fixed image; opening and uncertain settlement repair all input hints. Ordinary progress touches only the affected input. RoundRobin stores its last selected member in Source state; Strict retains a cursor per present priority group, so higher-priority preemption does not reset lower ties.

Required-mode scheduling survives close and replacement. None scheduling resets on reopen and uses no ordinary per-message progress images. In None mode, reliable delivery replays from the retained floor and AllowLoss resumes at its committed loss floor. [Wire and recovery contract](recorded-acknowledged-progress.md) · [Lesson 19](../examples/primer/19_source_selection.cpp)

The [Milestone 5 integration study](../benchmarks/results/milestone-5-integration/REPORT.md) reports 1/2/4/8-input measurements on macOS ARM64 and Linux ARM64 and compares the common one-input path with the preceding `main` release. It documents differences in recording, acknowledgment and buffering. The [initial Source study](../benchmarks/results/milestone-5-source-selection/REPORT.md) retains the earlier measurements and regressions at their measured revisions.
