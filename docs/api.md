# Public C++ API contract

Framework **0.9.7** supports fixed Binary and bounded byte payloads, including FIX TagValue and SBE labels. Sources offer cancelable receive with Spin or Linux `eventfd`. Reliable direct writers can wait for transport credit. An eligible disk-limited producer can reclaim consumed history. The native Session format is **5.13**, producer log format is **3.3**, connection format is **5.3**, Source progress format is **3.0**, and synchronization revision is **2**. Recreate Sessions from earlier native formats. [Payload profiles](bounded-byte-payloads.md) · [Labeled payloads](labeled-payloads.md) · [Endpoint waits](endpoint-waits.md) · [Recorded retention](#recorded-retention)

The [programmer primer](primer.md) contains thirty runnable lessons using these public headers and explicit Result checks. The [complete public interface review](public-interface.md) also contains proposed full-roadmap APIs. Its isolated `angaria::proposed` declarations are compile-only. The earlier v0 API and Session-gated messaging engine are retired.

## Headers

| Header | Contract |
| --- | --- |
| `angaria/identities.h` | Typed entity IDs, schemas, Session/Task claims, publication IDs and exact delivery tokens. |
| `angaria/descriptors.h` | Owning registration descriptors, Session limits and policy settings. |
| `angaria/results.h` | Typed failures, owned publication outcomes and caller-buffer reports. |
| `angaria/message.h` | Consistent MessageHeader in owning Message and borrowed MessageView; Delivery wraps a view and token. |
| `angaria/runtime.h` | Session, Task, QueueWriter, SourceQueueSet and all-destination PublishingQueueSet operations. |
| `angaria/text_pools.h` | Session-local interning, reference lookup and capacity counters. |
| `angaria/serialization.h` | Schema-driven JSON, XML, CSV and plain-text payloads. |
| `angaria/registry.h` | Definition registration, discovery, activation and current/historical snapshots. |
| `angaria/payload.h` | Exact schema-driven Binary payload codecs and supported scalar and compound values. |
| `angaria/message_record.h` | Bounded portable publication framing, independently versioned from native storage. |
| `angaria/capture.h` | Bounded readers/writers of flat portable records through caller-owned streams. |
| `angaria/inspection.h` | Owning exact schema catalogs and generic bounded text rendering. |
| `angaria/log.h` | Frozen accepted-producer cuts, owning LogRecords, filtered cursors, rewind, inspection and flat export. |

## Identities and tokens

Task, Queue, Source Queue Set, Publishing Queue Set and Message type IDs are distinct 16-bit C++ types; zero is invalid. Source and Publishing IDs share the Queue Set namespace. Field IDs have 32 bits and require the `0xEE` high byte. A schema is an exact message type/version pair. A Session has an opaque 128-bit identity.

A TaskClaim identifies its Session, logical Task and incarnation. PublicationId adds that producer incarnation's sequence. Queue sequence is separate: it records acceptance order on one connection and continues across producer replacement. Several outgoing Queues share one Task-owned log and ID issuer, so their Queue sequences must not be confused with the producer's publication sequence.

For acknowledged delivery, DeliveryToken contains the exact consumer claim, Source, Queue, Queue sequence and issuance. Repeated receive retains the current token. Release, close/reopen or consumer replacement can issue the same message under a new token; an old token cannot finish that new issuance. Explicitly unacknowledged delivery returns MessageView and creates no token obligation.

## Session creation and Registry attribution

`Session::create(options, creator)` creates a new exclusive directory and returns CreatedSession with its Session and creator Task. The creator is a Process Task, consumes Task ID 1 and supplies initial Registry attribution. `Session::attach(directory)` validates the current native format and supported ABI before access. The supported profiles are Linux x86_64/ARM64 and macOS ARM64; macOS x86_64 is request-only qualification.

SessionOptions `_maxLogBytes` bounds administrative definitions/journal bytes. `_producerLogBytes` and `_producerLogPublications` bound each producing Task's accepted-message reservation separately, defaulting to 64 MiB and 65,536. Bounds bind at creation. Returning Queue credit or acknowledging processing does not reclaim immutable log space.

`Session::registry()` supplies an inspection view without mutation authority. `Task::registry()` retains that Task's claim and supplies its actor attribution for permitted setup operations. Exact registration retries preserve definitions; changed descriptors under the same identity conflict. Current Task liveness and claims are administrative diagnostics, not the authority to infer message acceptance or processing completion.

## File-based Sessions

`Session::create_from_file(configuration, creatorName)` parses TOML through cpptoml, validates the complete effective setup and publishes no partial Session on failure. `Session::attach_from_file(configuration)` validates immutable effective settings and supplied definitions without registering or changing them. Relative Session paths resolve from the configuration file's parent. See [the complete configuration schema](configuration.md), including acknowledgment overrides and producer-log reservations.

## Capacity defaults and named setters

`CapacityLimits{}` starts with the bounded [C++ default profile](configuration.md#capacity-limits). `SessionOptions::_limits` uses that profile. Override individual capacities through named setters:

```cpp
auto limits = CapacityLimits{}.tasks(16).queues(128).source_sets(16);
```

Unspecified capacities retain their defaults. Setters modify an existing object and support chaining; chaining on a temporary returns a value that can be stored safely. Positional capacity lists are not supported. Setter names follow the project's `snake_case` convention.

`CapacityLimits::empty()` explicitly sets every capacity to zero. Individual facilities can also be disabled with a zero-valued setter. All settings still pass through normal validation; an empty profile cannot create a session until it has room for its creator Task and required resources.

These defaults apply to new programmatic sessions. TOML capacity keys remain required. Existing-session attachment uses the recorded effective limits and validates any supplied configuration against them.

## Ephemeral Queue endpoints

Use `Task::open_ephemeral_writer` and `Task::open_ephemeral_source` for ephemeral Queues. The writer issues live publication IDs and returns the accepted Queue sequence. The Source delivers a borrowed MessageView and returns credit when its next receive begins. [Delivery, outcomes, and replacement](ephemeral-queue.md)

## Producer log capacity

Set optional `TaskDescriptor::_producerLogBytes` and `_producerLogPublications` overrides when registering a producer Task. Omitted budgets inherit the corresponding `SessionOptions` defaults. Set `_producerLogSegmentBytes` to reserve new segments as needed within the Task's byte budget. Omitting the segment size selects a preallocated file. Each Task owns a separate log shared by all its recorded outgoing Queues and Publishing sets. [Configuration and effective budget rules](configuration.md#tasks)

For disk-limited recording, set `_producerLogDiskLimited` and `_producerLogSegmentBytes` and leave both cumulative overrides unset. This profile supports direct `RecoverFromLog` Queues whose Sources use `AcknowledgmentMode::None`. Recording uses bounded segment windows and a disk-backed index for retained history. The configured segment size limits the encoded bytes that fit in one record. A successful receipt releases Queue credit, and the accepted record stays in the log.

`Task::producer_capacity()` returns a `ProducerCapacity` with `_usedBytes`, `_reservedBytes`, `_remainingBytes`, `_usedRecords`, `_reservedRecords`, and `_remainingRecords`. The byte counts cover the logical range after the fixed 4,096-byte producer header. Used bytes include record framing and alignment. For a segmented log they also include committed segment headers and space skipped to move to those segments. Reserved bytes report the configured capacity after the producer header, including segments that have yet to be allocated. Each initial append and each Partial retry that accepts new destinations consume a record. Exact repeats and rejected sends leave the counts unchanged. Returning Queue credit and acknowledging delivery also leave them unchanged.

For disk-limited producers, `_diskLimited` is true and the four `_reserved*` and `_remaining*` fields are zero. `_usedBytes` and `_usedRecords` describe the retained committed history. `_allocatedBytes` accounts for the producer control and finalized payload and index files, including any finalized extent prepared ahead of commitment. If reclamation was interrupted, the next reclamation call can reconcile an unlink that completed before its progress was recorded. `_filesystemAvailableBytes` is an optional snapshot of available filesystem space. Other workloads and the filesystem's allocation rules can affect the next allocation.

Read capacity using an attached owning Task after the catalog is sealed. Before the seal the query returns `InvalidState` and leaves setup open. A Task without a recorded outgoing Queue returns `NotActive` once the catalog is sealed. The first read after replacement can open and recover the owned log. A warm query samples the committed tail and record count under that Task's producer lock. The counts describe one instant. A later sender may consume capacity. The next send needs one contiguous range for its complete encoded record and Queue credit for its destination. Reserving a segment also needs enough host filesystem space. [Runnable capacity example](primer.md#26-give-orders-and-telemetry-separate-producer-budgets) · [Runnable disk-limited example](primer.md#29-keep-the-queue-small-as-the-recording-grows)

## Recorded retention

An owning `QueueWriter` can query and reclaim history when its disk-limited Task has exactly one outgoing `RecoverFromLog` Queue and its Source uses `AcknowledgmentMode::None`. `recorded_retained_range()` returns the inclusive first and last publication IDs and Queue sequences as a `RecordedRetainedRange`. An empty log has absent publication IDs and zero sequence endpoints. `_hasExpiredHistory` reports whether reclamation retired an earlier prefix. Ineligible writers return `UnsupportedPolicy`.

Call `reclaim_recorded_prefix(throughQueueSequence)` with an inclusive Queue sequence at or below returned credit. A cutoff beyond returned credit returns `InvalidArgument`. The operation can remove only whole payload extents and whole index extents that precede the retained range. It keeps the extent containing the newest record even after credit returns for that record. `RecordedReclamation::_retained` reports the new range and `_reclaimedBytes` sums the file lengths removed by that call. A successful call can reclaim zero bytes. The byte count is file accounting. Filesystem availability can change independently.

Before reclaiming, close the Source that reads this producer and release any archive and cursors that captured it. These readers hold shared guards on this producer, including while a Source can still expose borrowed bytes. An existing reader causes `OwnershipBusy` before the retained boundary changes. A Source or archive open can also return `OwnershipBusy` during reclamation. Owning message copies can outlive their Source or archive. After interruption, query the retained range and retry reclamation to finish any pending removals. [Runnable retention example](primer.md#30-reclaim-consumed-recorded-history)

## Registration and activation

Register the complete catalog of Tasks, Fields, exact message schemas, Queues and Queue Sets before starting messaging. A Source can receive from several Active Queues. A Publishing Queue Set can accept one publication for several Active Queues owned by its Task. Activate complete connections in dependency order. Before messaging starts, supported Registry APIs can finish draft setup and edit permitted metadata.

The first successful endpoint opening or publication-ID issuance seals an authoritative, checked catalog. New registrations and topology edits then fail rather than changing established bindings or schema caches. Exact unchanged registration retries remain idempotent. The sealed payload bindings identify each exact schema and its validation profile. MessageHeader selects the binding. A Task's outgoing QueueWriter handles share one producer-log owner and issuance/recovery state.

## Current and historical Registry snapshots

`Registry::snapshot(revision)` returns an owning coherent definition snapshot: Tasks, Fields, exact schemas, topology states and membership. Omission selects current Registry revision; zero is InvalidArgument and a future revision is NotFound. Historical cuts preserve definitions and topology at that Registry revision. They do not reconstruct earlier Task liveness, message-log tails or consumer receive order.

Use `Registry::task_status(id)` for one current ownership observation or `Registry::task_statuses()` for all registered Tasks in Task ID order. The batch validates the Task catalog once under the Registry gate. It samples the native claims during that call, so a process can exit before its result is used. Both queries return the last attachment details for a detached Task when available. Thread ownership also depends on the live parent Process incarnation. The [operator command](operator-inspection.md) reports this ownership observation separately from its topology snapshot.

Snapshots retain no Task claim and remain usable after native handles close. Session attachment and snapshot acquisition may validate/recover administrative state. General foreign-ABI or physically read-only Session attachment is not supplied by these APIs.

## Endpoint ownership and lifetime

Session, Task and endpoint handles are movable. Task, actor-bound Registry views and endpoints retain their applicable claims. A Process Task serializes individual shared producer operations locally; applications preserve their intended ID-issuance/send order and synchronize their own mutable buffers and use of a common Source. A Thread Task belongs to its attaching thread and retains its registered parent Process claim. Claim replacement advances incarnation after the old lifetime owner is gone.

A fork child **must exec before using any Angaria API**, including a fresh Session create/attach. Existing inherited state is not a supported shortcut. Empty/moved-from or ownership-invalid handles return the documented typed errors on Result operations; plain identity/accessor operations can throw std::logic_error.

Opening a Draft endpoint returns NotActive; a mismatched owner returns WrongOwner. An already open Source for the same live claim returns OwnershipBusy. Acknowledged close releases its current pin without acknowledging it; unacknowledged close ends its borrow. Copies made while a MessageView is valid keep their complete observed header, owned payload and exact decoding context after endpoint closure.

Established ID issuance, send/status, receive, acknowledgment/release/close and committed watermark reads do not acquire the Session administrative gate. Administrative setup, admission and Task claim work still use their own coordination. This is independent messaging ownership, not a promise that every operation is lock-free or has bounded wall-clock latency.

## Binary payload codecs

Step 3.1 implements `BinaryPayloadCodec`, compiled from an exact `SchemaId` and an explicit payload byte cap. `from_registry` takes one consistent snapshot; `from_snapshot` also accepts a previously captured catalog. The codec owns resolved Field descriptors and their order, and retains read-only pool access if the layout uses pooled text. It holds no Task claim or Registry view. `schema()` and `payload_size()` identify its layout; `fields()` borrows its ordered descriptors for the codec's lifetime.

`PayloadValue` distinguishes ordinary char, integer, and floating-point values from distinct logical alternatives such as `bool`, `BitFieldValue`, `EnumValue`, and `FixedAsciiValue`. Step 9.2 adds wide masks, dates, times, durations, sequence numbers, and GUIDs with their own [value types](scalar-formats.md#declare-fields-in-toml). Step 9.3 adds the owning `ArrayValue`, `TupleValue`, and `GroupValue` alternatives. Step 9.4 adds `SymbolValue` and `Utf8StringValue`. Intern these values before encoding and supply the originating Session’s pools when compiling a codec from a snapshot. [Compound values](compound-fields.md#declare-and-use-compound-fields) · [Pooled text](text-pools.md)

Optional [Field constraints](field-operations.md) apply to encoding, decoding and fresh native admission. Closed enum Fields continue to enforce their declared values and labels.

`ScalarValue` remains an alias for `PayloadValue`. Exhaustive variant visitors need cases for the added alternatives. Enum values wrap an `IntegerValue` of the exact underlying width and sign. Fixed ASCII owns its text bytes. `encode` accepts exactly one matching alternative for each Field occurrence and returns owning bytes. `decode` requires exactly the compiled payload length and returns owning values. Fields are packed in schema order with explicit little-endian integer and IEEE floating-point representations. Repeated Fields and empty schemas remain meaningful. Each codec preserves the meaning of its exact schema.

`encode({values...})` provides initializer-list construction under the codec's byte cap. `encode_into(values, output)` requires a byte span of exactly `payload_size()` bytes and returns `OperationResult`; all validation/allocation completes before copying, so errors leave caller output unchanged. These APIs construct application-memory payloads. Step 3.4 wraps them in portable message records below; step 4.6 accepts these payload bytes through direct Queue sends. `validate(payload)` checks the exact packed representation without constructing decoded values and is used by Binary send admission.

Malformed or ambiguous selected definitions, invalid widths, mismatched values, and incorrect byte lengths return `InvalidArgument`. Missing exact schemas/referenced Fields return `NotFound`; recognized unavailable Field representations return `UnsupportedPolicy`; byte/allocation limits return `CapacityExceeded`. A zero cap is valid for an empty schema. Full layout, lifetime, and error rules are in [the payload contract](message-payload.md), demonstrated by the [ninth primer program](../examples/primer/09_payload.cpp).

## Canonical message records

Step 3.4 implements `MessageHeader`, `MessageRecord`, `MessageRecordView`, and `MessageRecordCodec`. The header owns an exact schema, payload format/byte count, full producer `PublicationId`, initial publication UTC time, and user flags. Encoding version 1 uses an explicit 80-byte little-endian header followed immediately by the payload. This portable record has its own encoding version, independent of the native Session format.

Every header/record encode or decode requires `maxRecordBytes`, including header and payload. `encode_header` and `decode_header` operate on exactly 80 header bytes and validate the announced total before payload allocation. `encode` returns owning record bytes; `decode_view` borrows only the input payload; `decode` owns an independent header/vector. Whole-record decoding requires exactly one complete record. `encode_into` accepts the exact output span and preserves it on errors, including overlapping payload/output spans.

All eight stable payload-format codes are preserved with their exact bytes. `decode_binary(record, codec, schemaSession)` additionally requires Binary, the exact codec schema, and a matching independently retained source Session identity. A same-numbered schema from another Session or a different same-sized version returns `SchemaConflict`. Use the matching Registry as the source of the definitions. [Portable message formats](message-record.md)

`MessageRecord::view()` is allowed on lvalues and borrows their payload storage. `MessageRecordView::message()` preserves the complete header in a borrowed `MessageView` with the same backing-storage lifetime. Encoding version 1 rejects any optional destination metadata it cannot store. Initial publication time is distinct from the optional per-destination enqueue/dequeue metadata in MessageHeader. Complete bytes, errors, lifetime, and receipt boundaries are specified in [the message-record contract](message-record.md) and demonstrated by [primer lesson 11](primer.md#11-wrap-a-payload-in-a-message-record).

These codecs construct application-memory bytes. MessageView is the borrowed input consumed by direct send; codec encoding does not issue publication identities or perform delivery.

## Capture and generic inspection

Step 3.5 implements `MessageCaptureWriter`, `MessageCaptureReader`, and `MessageInspector`. A [capture](capture-inspection.md) contains consecutive canonical records, with no additional file header or embedded schema catalog. Stream wrappers borrow a caller-owned stream and require record/aggregate byte caps. Writers validate before output; a partial I/O failure is terminal. Readers return an owning record, clean EOF, or a terminal contextual error. Counters count only complete successful records from the stream's initial position.

`MessageInspector::from_session(session, limits)` obtains one consistent Registry snapshot. `from_snapshot(schemaSession, snapshot, limits)` accepts an independently retained Session identity and definitions. Inspectors own only Field/schema definitions and retain no Session or Task claim. Copies remain independent; moved-from inspectors return `InvalidState`. Later definitions require a new inspector. Native snapshot acquisition uses the ordinary Session API before inspector catalog preflight.

`inspect(recordBytes)` or `inspect(recordView)` validates framing, source Session, and exact schema version, then returns owning ASCII text. It decodes Binary scalar and compound Fields. Names, labels, and values are escaped so Field order, enum numbers and labels, bit widths, ASCII padding, and IEEE special values remain visible. Missing schemas return `NotFound` and a different Session returns `SchemaConflict`. Bounded opaque, FIX TagValue, and SBE messages render their schema, format, and actual byte count.

`InspectionLimits` bounds whole-record bytes, retained/expanded catalog definitions, and per-record text. Catalog preflight precedes inspector copies; repeated Field definitions are charged before compiling a selected layout. These size budgets do not measure exact process memory. The `angaria_inspect` CLI adds aggregate capture/output limits and closes native handles before capture I/O. Native catalog attachment can recover/write the Session and requires a compatible profile. See the [complete contract](capture-inspection.md) and [primer lesson 12](primer.md#12-capture-and-inspect-multiple-message-types).

Step 3.6's [process qualification](process-exchange.md) uses these same APIs in independent executables. A retained inspector keeps its original schema catalog while other processes add a version and replace a producer claim. Cold inspectors read every retained version after applications exit. This step adds an example and qualification coverage without changing public API or persisted formats.

## Messages and receive events

Direct sending accepts MessageView with an exact registered schema, its payload format, the actual byte count and flags. An oversized fresh bounded byte send returns `PayloadTooLarge` before credit or acceptance changes. The explicit PublicationId and runtime clocks establish stored provenance; sending leaves the caller's input header unchanged. A valid received view has the same MessageHeader model, adding its observed Queue/consumer/time context. `copy_message(maxBytes)` preserves that observed header and owns independent bytes; it does not manufacture a token or advance processing.

`ReceiveResult` has `Delivery`, `MessageView`, `DeliveryGap`, `ReceiveTimeout` and `Error` alternatives. Required acknowledgment, the default, returns Delivery and retains one pin until acknowledge/release/close. None returns MessageView without processing certification. Its next admitted receive ends the preceding borrow. A replacement reliable unacknowledged Source starts at the first retained Queue sequence, so it may deliver retained messages again. `allow_loss` inputs return an exact DeliveryGap for skipped stale sequences with the accepted log records preserved. The conservative acknowledged prefix cannot cross a gap. Gap notifications can repeat after reopening. See [configured allowed loss](public-runtime-admission.md#configured-allowed-loss).

Zero-time receive makes one nonblocking attempt. Positive Spin receive polls until its monotonic deadline. Negative or overflowing durations reject. A bounded log scan can return a nonblocking timeout before readiness is resolved. A Source supports several Active inputs under Strict, Fair, RoundRobin or WeightedRandom, with one Source-wide acknowledged pin.

## Publication outcomes and output buffers

`QueueWriter::send(id, message)`, `PublishingQueueSet::publish(id, message)` and `Task::publication_status(id)` return `Result<PublicationOutcome>` with an owned destination vector. Buffer-taking overloads return `PublicationReport` borrowing caller-supplied destination storage. Check `_error` before interpreting `_status`. An undersized send or publish buffer prevents a new acceptance. An undersized lookup buffer leaves the original acceptance unresolved by that call.

| Outcome | Meaning |
| --- | --- |
| Accepted | All destinations accepted and the immutable record committed. Processing is tracked through separate acknowledgment. |
| Rejected | No destination accepted this attempt. An issued but unused ID lookup has no destinations. |
| Partial | The record committed for some destinations of a partial Publishing set. Each rejected destination reports `QueueFull` and has no Queue sequence. |
| OutcomeUnknown | Final acceptance could not be established. Retain the original ID and resolve it with status lookup. |

A full logical Queue returns a known rejected destination with QueueFull, without recording a new publication or retiring an otherwise eligible ID. Let its consumer return credit and retry that same eligible ID. Producer-byte or publication-count exhaustion returns LogFull. Identical repeats of a retained accepted ID return its original outcome and changed content conflicts. A replacement can query retained IDs from the same Task's earlier incarnations. Fresh sends require the current claim. After reclamation, a status query or send using an ID before the oldest retained ID returns `HistoryUnavailable`. A caller-buffer report pairs that error with `OutcomeUnknown`. A missing ID inside the retained lookup range still yields a known rejection on status lookup.

Open an Active Publishing set with the producer Task's `open_publishing_set` using its ID or name. The report preserves the full destination order configured before sealing. With all-destination policy, a full recover-from-log Queue reports `QueueFull` and eligible peers report `AcceptanceAborted`. With partial policy, eligible peers accept and get Queue sequences. If all routes reject, the same still-eligible ID can be submitted after credit returns. A partial commit retains the ordered outcomes for lookup and identical repeats. Explicit `retry` for routes of an already accepted publication remains planned. [Publishing contract](publishing-contract.md) · [Primer lesson 21](primer.md#21-publish-one-message-to-two-independent-consumers)

Accepted DestinationOutcome values include optional `_queueSequence`. `QueueWriter::acknowledged_sequence()` returns a committed processing lower bound for that same Queue; it may lag after interruption. Comparing that watermark with an accepted destination's Queue sequence lets a producer observe certified progress. Compare neither another Queue nor PublicationId's producer sequence. Unacknowledged mode returns UnsupportedPolicy for this query. It is separate from send acceptance and transport credit, and a caller must not turn a lagging watermark into a rejection claim.

## Frozen accepted logs and replay

For a targeted cut, call `LogArchive::capture_queue_producer(session, queue, limits)`. This captures only the selected Queue's producer. It preserves the matching schema catalog and the producer's full native destination outcomes. On the archive, call `replay_queue(queue, firstSequence, lastSequence)` for an inclusive Queue sequence range or omit the last sequence to read through the cut. Requests into an expired prefix and ephemeral Queues return `HistoryUnavailable`. A range beyond the cut returns `NotFound`. With an omitted end, the immediate successor to the cut yields an empty cursor. `inspect_queue` renders the selected records using the same bounded inspection as `inspect`.

`Session::recorded_producer_status(task, limits)` reports committed physical record and byte usage, retained original publication IDs, and accepted sequence bounds for that producer's Queues. `Session::queue_pressure(queue, limits)` reports sampled accepted and returned transport sequences. The difference reports lag for an allowed-loss Queue. A reliable recorded or live ephemeral Queue also reports available credits. An ephemeral sample applies to a live mapping and is unavailable after the mapping ends. Each call has its own observation boundary and takes no Task or endpoint claim. [Operator contract](operator-inspection.md)

`LogArchive::capture_live(session, limits)` captures the retained accepted records of an already admitted Session. Each producer has its own retained start and committed-tail cut. A capture keeps each eligible producer's reclamation guard until the archive and its last cursor are destroyed. Administrative Session attachment and capture setup require the supported native profile. Each producer is captured independently of other producers and of consumer execution order.

`publications(filter)` creates a LogCursor, selecting by producer Task, exact SchemaId and/or accepted Queue. Between producers it iterates Task-ID order; within a producer and each Queue it preserves accepted record order. `read_next()` returns an owning LogRecord, end-of-cut as an empty optional, or Error. The record owns its Message with publication header and bytes, plus accepted destination context including Queue sequence and enqueue time. It contains no fabricated consumer/dequeue observations, processing receipts or live DeliveryToken. `rewind()` restarts the same cut, not a new live capture. Owning records survive cursor/archive/Session closure; backing files must remain in place while archives read them.

ArchiveLimits bound native encoded record bytes, configured publication and file reservations for bounded producers, and the retained record count and logical bytes at the cut for disk-limited producers. These are representation limits. `catalog()` supplies the matching owning RegistrySnapshot. `inspect(stream)` uses MessageInspector for exact schema names, Field names/types and decoded values alongside native destination outcomes. ArchiveLimits `_maxTextBytes` defaults to 16 MiB for the aggregate rendered output, including the summary and each complete record unit; a CapacityExceeded error leaves only complete units. The inspector also retains its separate default 16 MiB catalog budget; an I/O failure may leave a partial final output unit. `export_capture(stream)` writes ordinary flat portable publication records, with no receipt/catalog bundle. Keep the exact source catalog for decoding; I/O failure can leave a complete prefix and partial final record in the caller-owned output stream.

[Primer lesson 18](primer.md#18-replay-accepted-messages-and-export-a-capture) runs this API over the three real accepted messages from lesson 15, then inspects the export with the existing public CLI. It replays messages into application code without mutating live progress. Advanced replay pacing/checkpoints, execution tracing, receipt snapshots, republishing and self-contained catalog bundles remain proposed; ordinary message logs cannot reconstruct the exact order in which a consumer executed handlers.

## Validation

Public lifecycle and process tests cover shared producer ownership, several outgoing Queues, exact schemas, Process/Thread parent claims, known backpressure, interruption/replacement, committed progress and independence from the Session gate. Log tests cover frozen cuts, filters, rewind, limits, owning records, export and inspection. Performance checks measure the real public API against nanomsg with recording and acknowledgment boundaries labeled. See [public runtime admission](public-runtime-admission.md), [performance qualification](public-runtime-performance.md) and the [configuration contract](configuration.md).
