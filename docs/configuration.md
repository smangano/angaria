# Angaria configuration and lifecycle contract

The TOML factories and programmatic setup use the same descriptor and policy validation. The current runtime uses native Session format **5.13** with required mask **0xff**, producer log format **3.3**, connection format **5.3**, Source progress **3.0**, and synchronization revision **2**. Recreate development Sessions from earlier formats before using this runtime.

Configuration files use TOML through cpptoml revision `fededad7169e538ca47e11a9ee9251bc361a9a65`. The syntax contract targets TOML v0.5.0, which the upstream README documents. The [trading configuration](../examples/trading.toml) illustrates the three-process topology from the [milestone 1 plan](milestones/milestone-1.md). [cpptoml source](https://github.com/skystrife/cpptoml/tree/fededad7169e538ca47e11a9ee9251bc361a9a65)

The current native profile supports two-plane administrative storage, fixed Binary and bounded byte schemas, multi-input Sources, cancelable receive with Spin or Linux eventfd, and recorded direct and Publishing delivery. Bounded producer logs support recover-from-log and allowed-loss Queues with either acknowledgment mode. Acknowledgment is required by default. Several outgoing recorded Queues of one Task share its producer log. Disk-limited recording is available for reliable direct Queues whose Sources use no acknowledgment. The message header selects the exact schema. The [YAML, JSON, and XML converters](configuration-tools.md) emit TOML for the same loader.

The example registers three process Tasks, MarketData, StrategyHost, and Risk, plus the Strategy thread Task hosted by StrategyHost. Strategy owns StrategyInputs and produces StrategyToRisk. MarketDataUpdates names the Strategy and Risk destination queues. Its capacity values illustrate a bounded configuration. The [primer's TOML lesson](primer.md#7-move-setup-into-a-toml-file) provides a smaller runnable starting point.

## File structure and values

The root key `config_version` is required and must be an integer from `1` through `7`. Version 1 provides the ordinary scalar Field syntax. Version 2 adds the [basic logical Field forms](logical-fields.md#toml-version-2) and int8. Version 3 adds [bounded byte schemas](#bounded-byte-message-declarations). Version 4 adds [extended scalar Field forms](scalar-formats.md#declare-fields-in-toml). Version 5 adds [compound Field forms](compound-fields.md#declare-and-use-compound-fields). Version 6 adds [Symbol and UTF-8 string Fields](text-pools.md#declare-pooled-fields). Version 7 adds [optional Field constraints and units](field-operations.md). Each later version accepts the earlier forms. Each version uses `session` and `limits` tables, optional `defaults` tables, and arrays of tables declaring Tasks, Source Queue Sets, Queues, Publishing Queue Sets, Fields, and Messages. Declaration arrays may be omitted or empty. Each declared category must fit its reserved capacity.

Names and references are case-sensitive strings. During creation a reference names a declared entity of the required kind; declaration order does not constrain forward references. During file-based attachment a reference may also name an entity already registered in the Session. Entity names identify one entity in their Registry namespace. Source and Publishing Queue Sets share the Queue Set namespace. Duplicate declarations and conflicting identities are configuration errors, even when duplicate descriptors are identical. The optional `doc` key supplies documentation for each declared Task, Queue, Queue Set, Field, or Message.

TOML integers are signed 64-bit values. The loader validates sign and the destination range before converting to an unsigned capacity, identifier, version, seed, or priority. Positive means greater than zero. Values must have their specified TOML type: a quoted number or a floating-point value does not satisfy an integer setting. Unknown tables and keys are rejected so misspelled settings cannot silently select defaults.

## Session

| Key | Type | Contract |
| --- | --- | --- |
| `session.name` | String | Required session name. |
| `session.application_version` | String | Optional application version, defaulting to an empty string. |
| `session.directory` | String | Required directory for session files. A relative path resolves from the TOML file's parent directory. |
| `session.max_log_bytes` | Integer | Required positive limit for the administrative Session file: Registry definitions, topology and administrative journal. Message recording uses the independent per-producer limits below. |
| `session.producer_log_bytes` | Integer | Default byte limit for a producing Task's bounded log. Optional, default **67,108,864** (64 MiB), at least 4,288, a multiple of 64, and within the build's supported geometry. |
| `session.producer_log_publications` | Integer | Default committed-record limit for a producing Task's bounded log and dependent indexes and progress. An initial publication and a retry that accepts new destinations each consume one record. Optional positive integer, default **65,536**, no larger than `(producer_log_bytes - 4096) / 192`. |
| `session.storage` | String | Administrative storage layout. Defaults to `two_plane`. The reserved value `segmented` returns `UnsupportedPolicy`. |
| `session.segment_bytes` | Integer | Reserved allocation unit for the future segmented administrative layout. Specifying this key with `two_plane` is an error. |

Session creation identifies a process Task as its creator, as defined by the [public API contract](api.md). That Task consumes a reserved entry and supplies initial registration attribution.

The storage mapping and allocation settings bind when a session is created. `Session::create_from_file(path, creator)` requires the creator to name a declared Process Task and consumes that declaration's entry, without adding an extra Task. It validates the complete configuration before initial registration, then registers definitions and activates complete nonempty topology through the common runtime path. The completed directory is published exclusively only after setup succeeds. A failure does not publish a partial Session or replace an existing target.

`Session::attach_from_file(path)` locates the existing Session through the resolved directory, reads its recorded effective configuration, and validates compatibility. The Session name, application version, administrative log byte limit, both producer-log limits, storage/segment settings, capacity limits and effective policy defaults (including acknowledgment mode) must match or return `ConfigurationMismatch`. If a declaration supplies a schema type and version already registered in the Session, its payload profile and maximum must match too. The actual canonical directory can differ from the recorded creation location after relocation. Attachment checks declarations and references without applying registrations, changing topology, or claiming Tasks. Normal Session validation and interrupted recovery may still write to the underlying file. Configuration changes take effect through a new Session or explicit supported Registry APIs.

For services that rely on their TOML declaration for the meaning of message bytes, pass `FileAttachmentPolicy::ExactWireLayout` to `Session::attach_from_file`. Each declared schema must already exist at its exact type and version, with the same ordered Field IDs, including repetitions. Explicit Field declarations must match the registered name, representation, logical metadata and constraints. Omitted declarations can still refer to registered Fields. The default `Compatible` policy keeps the existing compatibility checks.

A recorded Queue's effective ring capacity must fit the producing Task's effective record reservation during preflight. A bounded Task inherits the Session limit until it specifies a Task override.

## Capacity limits

The following TOML `limits` keys are required nonnegative integers. A zero limit reserves no entries or bytes for that facility. The C++ defaults apply to `CapacityLimits{}` and `SessionOptions::_limits`; TOML files still specify every key explicitly.

| Key | C++ default | Reserved capacity |
| --- | ---: | --- |
| `tasks` | 16 | Logical Tasks, including both process and thread Tasks. |
| `queues` | 128 | Named Queues. |
| `source_sets` | 16 | Source Queue Sets. |
| `publishing_sets` | 16 | Publishing Queue Sets. |
| `memberships_per_set` | 32 | Member queues in each Source or Publishing Queue Set. |
| `fields` | 256 | Registered Field definitions. |
| `message_schemas` | 128 | Registered message-schema versions. Each version consumes one entry. |
| `symbols` | 1,024 | Symbol entries. |
| `string_pool_bytes` | 1,048,576 | String record bytes, including length words and alignment padding. |

The [C++ API](api.md#capacity-defaults-and-named-setters) provides named fluent setters for overrides and `CapacityLimits::empty()` for an explicit all-zero profile. Defaults apply at new-session construction; recorded effective limits remain authoritative when attaching to an existing session.

Capacity limits bind at session creation and are recorded in the Registry. Configuration values must fit the build's supported ceilings and the [mapped layout's ranges and byte accounting](mapped-format.md). Source and Publishing Queue Set capacities together must fit 65,535 IDs. The initial declarations and activation resources must fit those limits and the session byte cap before creation can succeed. Registry names, documentation, and schema Field lists consume log arena bytes separately from the reserved application string pool.

New distinct pool values consume their Session reservation until the Session is retired. Use [capacity reporting](text-pools.md#capacity-and-lifetime) to monitor both pools.

Adding a queue consumes one queue entry and one membership in its Source Queue Set. Referencing that queue from a Publishing Queue Set consumes a membership in that publishing set. Multiple publishing references count independently. New registration can use remaining capacity before messaging seals the catalog. Retained historical identities and schema versions continue to consume their entries.

The Queue's configured slot count is a logical transport-credit bound, not permission to overwrite an outstanding obligation. A full Queue returns known-unaccepted `QueueFull` backpressure: no message is recorded and the caller can retry the same eligible issued ID after credit returns. Credit is separate from certified processing progress. Accepted immutable message bytes remain in the producer log after credit or acknowledgment; exhausting its byte or publication-count bound returns `LogFull`. Several outgoing Queues share that producer resource bound.

## Optional defaults

Per-entity settings override their corresponding configuration defaults.

| Key | Default | Allowed values |
| --- | --- | --- |
| `defaults.queue.ring_capacity` | `1024` | Positive integer for `two_plane` storage. |
| `defaults.queue.delivery` | `recover_from_log` | `recover_from_log`, `allow_loss`. |
| `defaults.source_set.selection` | `strict` | `strict`, `round_robin`, `fair`, `weighted_random`. |
| `defaults.source_set.acknowledgment` | `required` | `required`, `none`. Both retain message recording/replay. |
| `defaults.source_set.wait` | `spin` | `spin`, `eventfd`. |
| `defaults.publishing_set.acceptance` | `all_destinations` | `all_destinations`, `partial`. |

The runtime executes `two_plane`, `recover_from_log`, `allow_loss`, all four Source selection policies, either acknowledgment mode and both Publishing acceptance policies. Select `spin` on Linux or macOS, or `eventfd` on Linux to park a receive when its Source is empty. macOS rejects the named `eventfd` policy with `UnsupportedPolicy`. Reliable direct writers use the same configured policy when waiting for credit.

## Tasks

Each `[[tasks]]` entry has a required `name`. Its `kind` defaults to `process` and accepts `process` or `thread`.

A thread Task also specifies `process`, naming its parent process Task. A process Task omits that key. Runtime process and thread identifiers are recorded when a Task attaches. Configuration names logical participants.

In TOML version 3, `[[tasks]]` can specify `producer_log_bytes` and `producer_log_publications` for a producer. The equivalent `TaskDescriptor` fields are `_producerLogBytes` and `_producerLogPublications`. An omitted key independently inherits the Session default. After inheritance, the effective byte limit includes the 4,096-byte header, and the effective record count must fit at least 192 bytes per reserved record. For example, a small log with a lower byte limit will usually need a lower explicit record count as well. Each outgoing Queue's credit limit must fit the producer's effective record count. The bound applies to each Queue separately because accepted records draw from the shared Task budget.

In version 3, set `producer_log_segment_bytes` on a recorded producer Task to reserve a segment file when an append first needs it. The equivalent descriptor field is `TaskDescriptor::_producerLogSegmentBytes`. A segment size must be at least 4,288 bytes and a multiple of 64. A record must fit entirely in one segment after its 4,096-byte header. The bounded segmented profile allows up to 65,536 segments. Its final segment can be shorter so the files fit the Task's byte budget. The budget covers the control file, segment headers, encoded records, and unused space skipped at a segment boundary. Record count remains a separate limit. Omitting the segment size selects a single preallocated producer log file. [Runnable example](primer.md#28-record-and-replay-through-producer-log-segments)

Larger segments rotate less often and reserve more disk space on first use. They can increase completed throughput while making individual stalls longer. Filesystem allocation and virtual-memory behavior vary by platform. Measure the size on the volume your Session will use, with a representative payload size, offer rate and acknowledgment mode. Configure the chosen value in bytes when creating the Session. [Run the segment-size sweep](public-runtime-performance.md#tune-producer-segment-size)

Set the TOML boolean `producer_log_disk_limited = true` or `TaskDescriptor::_producerLogDiskLimited = true` with an explicit segment size to grow recorded history and its index as filesystem space permits. Omit both per-Task cumulative limits in this mode. The Session's default byte and publication limits apply to bounded producers. A disk-limited producer uses direct `recover_from_log` Queues with acknowledgment `none` at each Source. Active Publishing, required acknowledgment, allowed loss, and ephemeral output are unsupported for that producer. Each Queue still has a finite credit limit. A required file allocation that runs out of space returns `LogFull`, while committed records remain readable. [Capacity query](api.md#producer-log-capacity) · [Runnable disk-limited example](primer.md#29-keep-the-queue-small-as-the-recording-grows)

To enable explicit reclamation, configure the disk-limited Task with exactly one outgoing recorded Queue. Use the writer API to choose a cutoff at or below returned credit and release the relevant Source and archive handles before removing history. The oldest retained extent follows the configured segment size, so a few consumed records can remain until an entire extent becomes eligible. [Reclamation API](api.md#recorded-retention) · [Runnable retention example](primer.md#30-reclaim-consumed-recorded-history)

An explicitly supplied storage mode, budget or segment size for an already registered Task must match that Task's effective setting on attachment. Operational files may omit these keys or contain validated declarations for Tasks they would register on creation. Task definitions and their producer settings remain fixed after registration. The catalog seal binds that profile to each producer log. A Task with no outgoing Queues retains its minimal ID-only recording resource. A Task with ephemeral output rejects a configured segment size.

Programmatic Task registration uses the parent's typed Task ID. The parent must already be a registered Process Task and can be unattached. Exact re-registration compares name, kind, parent, documentation, and producer budget overrides, preserving the original registration metadata. A different descriptor under that name returns `Conflict`. File-based creation resolves parent names and registers Process Tasks before their Threads, independently of declaration order.

A Task may produce and consume. Individual Process-Task producer operations are serialized through their shared local owner. Applications preserve their intended ID-issuance/send order and coordinate mutable input/output buffers and access to a common Source. A Thread Task attaches on its owning thread while its parent Process claim is held; its handles retain that parent claim. After fork, a child must exec before any Angaria API use, including a fresh Session attachment.

## Source Queue Sets

Each `[[source_sets]]` entry contains the following keys.

| Key | Contract |
| --- | --- |
| `name` | Required Queue Set name. |
| `owner` | Required consumer Task reference. |
| `selection` | Optional override of the source selection default. |
| `wait` | Optional override of the wait default. |
| `acknowledgment` | Optional `required` or `none`, overriding `defaults.source_set.acknowledgment`. |
| `random_seed` | Optional for `weighted_random` only. Integer from 0 through `INT64_MAX`. If omitted, the runtime generates and records the effective seed at registration. |

Queue declarations provide membership and priority. The loader checks those relationships together. With `required`, a set owns at most one in-flight Delivery. Its owner acknowledges, releases or closes that pin before proceeding. Repeated receive keeps the same token. With `none`, receive returns MessageView without a token, and the next admitted receive ends the previous borrow. Both modes can copy a valid view to an owning Message with its complete observed header. Separate Sources have independent progress. A Source can receive from one or several Active input Queues under any implemented selection policy.

Steps 2.8–2.9 implement programmatic Queue/Queue Set registration, effective policy inspection, membership discovery, draft adoption/assignment, and activation. Source and Publishing names/IDs share one namespace. Creating or moving a Queue commits its definition and inverse Source memberships together. Exact retries compare resolved values, and a Source registration retry remains idempotent after Queues join it. Drafts may be incomplete for later programmatic setup; TOML declarations require the complete references shown here. The step 2.10 loader resolves and validates them before application.

## Queues

Use explicit `delivery = "ephemeral"` and positive `ephemeral_payload_bytes` to make a Queue fileless. Its ring capacity and per-slot byte limit bound the mapped allocation. Its Source must have one input and use `none` acknowledgment, `spin` wait and `strict` selection. Configure recorded and ephemeral outputs on separate producer Tasks. [Ephemeral Queue contract](ephemeral-queue.md)

Each `[[queues]]` entry contains the following keys.

| Key | Contract |
| --- | --- |
| `name` | Required queue name. |
| `producer` | Required producer Task reference. |
| `source_set` | Required Source Queue Set reference. |
| `priority` | Integer, default `1`. Strict selection permits 0 through 255. Fair and weighted-random selection require 1 through 255. |
| `ring_capacity` | Optional positive override of the queue ring-capacity default for `two_plane` storage. |
| `delivery` | Optional override of the queue delivery default. |

`ring_capacity` applies to the admitted two-plane Session layout with either recorded producer log layout.

An active queue has one producer owner and one Source Queue Set membership. The Source Queue Set identifies the consumer owner. The same queue can be referenced by several Publishing Queue Sets belonging to its producer.

## Publishing Queue Sets

Each `[[publishing_sets]]` entry has required `name`, `owner`, and `destinations` keys. The owner names its producer Task. Destinations are an array of queue names owned by that Task. Repeated destination names are configuration errors. The optional `acceptance` key overrides the publishing acceptance default.

Each accepted publication records its destination snapshot. The first messaging admission seals the membership order for the Session. Use `all_destinations` to require every configured Queue to accept together. Use `partial` to accept for eligible Queues while full Queues report `QueueFull`. The setting can appear on a set or in `defaults.publishing_set.acceptance`. Programmatic registration resolves the same policies. [Publishing contract](publishing-contract.md)

## Initial Fields and Messages

Optional `[[fields]]` declarations have required `name`, `type`, and `id` keys, plus an optional `doc` string. The type identifies a supported scalar or logical representation, such as `int64` or version-2 `bool`. The identifier is a full 32-bit value whose high byte is `0xEE`, matching the wiki's 24-bit effective Field identity. Unknown types and conflicting Field names or IDs are errors.

Optional `[[messages]]` declarations require `name`, `type`, and `version`, and accept an optional `doc` string. The type is an integer from 1 through 65,535. The version is an integer from 1 through 4,294,967,295. Fixed Binary is the default payload profile. It requires `fields`, an ordered array of Field names, which may be empty. It derives its exact size from the Fields.

A message schema is identified by its type and version. Multiple immutable versions may share a message type and name. Conflicting names for a type, conflicting types for a name, and repeated type/version declarations are errors. Every referenced Field must resolve.

Field IDs use the complete `0xEE000000`–`0xEEFFFFFF` range. Table capacity counts entries. Programmatic exact re-registration is idempotent. Conflicting Field IDs or names return `Conflict`, and conflicting schema definitions or type-name pairings return `SchemaConflict`. Message Field order and repetition are meaningful. All TOML versions accept `char`, `byte`, `int16`, `uint16`, `int32`, `uint32`, `int64`, `uint64`, `float32`, and `float64`. These types use fixed scalar widths in the encoded data.

Applications may register definitions programmatically within the same reserved capacities. TOML declarations supply initial registrations.

Step 3.3 adds version-2 `int8`, `bool`, `bits` with width 8/16/32/64, `enum` with an explicit integer base and closed value/label mapping, and `chars` with an exact positive ASCII byte size. The [logical Field contract](logical-fields.md#toml-version-2) specifies all keys, strict validation, and decimal-string enum values covering the full uint64 range. The [complete configuration](../examples/primer/logical-fields.toml) is demonstrated in [primer lesson 10](primer.md#10-encode-logical-fields-and-preserve-an-output-buffer).

Step 9.2 adds version-4 `bits` widths of 128 and 256 and the `date`, `time`, `date_time`, `timestamp`, `duration`, `sequence`, and `guid` types. The [scalar format contract](scalar-formats.md#declare-fields-in-toml) specifies each Field's keys, values, and representation. [Primer lesson 33](primer.md#33-encode-dates-times-and-other-fixed-width-scalars) runs with a complete example.

Step 9.3 adds version-5 `array`, `tuple`, and `repeating_group`. Declare child Fields before their parents. The loader calculates the Binary width from the child definitions and the repeat count or row limit. [Compound Field contract](compound-fields.md#declare-and-use-compound-fields) · [Primer lesson 34](primer.md#34-combine-arrays-tuples-and-repeating-groups)

Step 9.4 adds version-6 `symbol` and `string`. Declare the per-Field limit with `max_characters` or `max_utf8_bytes`, and reserve the corresponding pool under `limits`. [Pooled Field contract](text-pools.md#declare-pooled-fields) · [Primer lesson 35](primer.md#35-share-text-with-symbols-and-utf-8-strings)

Version 7 accepts `minimum`, `maximum`, `pattern`, and `units` on Field declarations. Bounds depend on the Field representation. See [Field operations and constraints](field-operations.md) and the [complete TOML example](../examples/primer/field-constraints.toml).

## Bounded byte message declarations

In versions 3 through 7, `payload_profile` accepts `fixed_binary` (the default) or `bounded_bytes`. For `bounded_bytes`, supply a positive integer `max_payload_bytes` and omit `fields` or set it to `[]`. The maximum must fit the native size and one-destination record bounds. A valid payload may contain any bytes, with lengths from zero through the declared maximum. A fixed Binary schema derives its width from its Fields and leaves `max_payload_bytes` absent.

A bounded schema can set `payload_format` to `"opaque_bytes"` (the default), `"fix_tag_value"`, or `"sbe"`. A fixed schema uses `"binary"` or leaves the format unset. The message header must match the registered format. A different format requires a new schema version. [FIX TagValue and SBE payloads](labeled-payloads.md)

```toml
config_version = 3

[[messages]]
name = "EncodedFrame"
type = 1
version = 1
payload_profile = "bounded_bytes"
max_payload_bytes = 1024
```

Use this declaration with the usual `session`, `limits`, and topology tables. The [runnable example's TOML](../examples/primer/bounded-bytes.toml) shows a complete file. Registering the schema records only its metadata. Each accepted publication consumes the actual encoded record size in the producer log. Archive limits independently bound reading and copying records. Changing the profile or maximum requires a new schema version. [Bounded byte contract](bounded-byte-payloads.md)

The TOML schema version is independent of the native format. All supported TOML versions create a format-5.13 Session on this runtime.

## Registration and activation

A new session validates the complete configuration and resolves defaults before applying its initial Registry declarations. Registration and relationship updates commit atomically so an interrupted update exposes a consistent Registry revision.

Exact-match re-registration is idempotent. A conflicting registration returns a specific error. Committed identities remain stable and are not reused for another entity during the session. Schema versions remain immutable.

Before messaging is sealed, additions within reserved capacity use atomic Registry updates. A draft queue can be created and assigned to a Source Queue Set before activation. Sending and receiving require active entities with complete ownership and membership. Active Source and Publishing Queue Sets have at least one member. Activation depends on complete definitions and allocated resources. A complete configured topology can be activated during session creation while its producer and consumer processes are offline. Empty sets remain draft until complete. Draft entities support subsequent programmatic setup.

Ownership adoption is allowed while an entity is draft. Once active, queue producer/source assignments and Source/Publishing Queue Set owners remain fixed under this initial contract. A replacement Task attaches to the same logical ownership with a new incarnation after the former claim is released. Competing live claims return ownership-busy.

Programmatic adoption requires a nonzero registered target Task, which may be offline. Source assignment can explicitly unassign a draft Queue by passing a zero Source ID. Activation order is Source, then its Queues, then Publishing sets. A Queue's activation budget includes its ring, definition, manifest, redo, and padding; insufficient space leaves it draft. Active Publishing destination replacement requires its owning actor, a nonempty list, and Active Queues owned by that producer. Exact unchanged operations remain no-ops at exhausted capacity/log/counters.

Before messaging admission, Source membership and Publishing destination edits validate and commit their definitions together. After the first successful endpoint opening or publication-ID issuance seals the catalog, new registrations and topology edits are rejected. Exact unchanged registration retries remain idempotent. Register every Task, Field, exact schema and connection before starting messaging; late schema registration cannot silently invalidate an established endpoint's decoder cache.

## Messaging admission and policy binding

Session storage, entity capacities, producer-log bounds and policy defaults bind at Session creation. Entity overrides resolve before activation. The first successful endpoint opening or publication-ID issuance admits messaging and seals a checked catalog. All exact schemas and outgoing Queue bindings are then cached under that authority. New schema registration or topology edits require another fresh development Session; the current runtime provides no live reconfiguration engine.

Established ID issuance, send/status, receive, acknowledge/release/close and committed-acknowledgment watermark reads operate on producer/connection resources without the Session administrative gate. Cold setup, Task claims, catalog operations and admission still use administrative coordination. A full or paused independent connection must not become a global Session messaging gate.

All four selection policies are implemented for bounded multi-input Sources. Both Publishing policies use either programmatic setup or TOML. Use the [Publishing contract](publishing-contract.md) for acceptance and explicit retry of rejected destinations.

## Acknowledgment, credit and replay

`required` receives a Delivery token for the exact consumer claim, Source, Queue, Queue sequence and issuance. Acknowledgment commits processing progress; release or close leaves unfinished work available for another issuance. Repeated receive retains the current pin. A stale token cannot finish a new issuance. Consumer replacement can redeliver work not known to be acknowledged.

`none` receives MessageView without a processing token. Recover-from-log uses returned Queue credit to admit further sends and replays from the first retained Queue sequence on reopening. Configured AllowLoss bypasses credit admission and resumes at its committed loss restart floor. Later unacknowledged messages can repeat under either policy.

Accepted public DestinationOutcome values expose their optional `_queueSequence`. For acknowledged Queues, `QueueWriter::acknowledged_sequence()` supplies a contiguous certified processing prefix that may lag after interruption and cannot cross a skipped sequence. Compare the Queue sequence with the watermark from that same Queue, not the producer's PublicationId sequence, which can interleave several outgoing Queues. Unacknowledged Queues reject this watermark query with `UnsupportedPolicy`.

Returned credit and processing acknowledgment update delivery progress. Eligible producers can reclaim consumed history through a separate writer operation. `LogArchive` captures retained records for inspection and replay independently of processing receipts and consumer execution order. Flat export contains ordinary portable message records. Retain the matching catalog for decoding. [Primer lessons 16 and 18](primer.md#16-receive-recorded-messages-without-acknowledgments) · [Recorded retention](api.md#recorded-retention)

## Validation and converters

Syntax failures include the input filename and the parser's line diagnostic where available. Semantic failures identify the configuration key path, offending value or reference, and violated rule. Unknown keys, unsupported policies, out-of-range values, unresolved references, conflicting identities, and exceeded capacities are explicit errors.

Use `angaria_config validate FILE` to check a TOML creation plan through the common loader. The converter uses that command before publishing TOML from YAML, JSON, or XML. It preserves supported scalar types, ordered declarations, and the meaning of source-relative Session paths. [Configuration tools](configuration-tools.md)

The [loader tests](../test/test_file_configuration.cpp) exercise public file factories, semantic failures, capacity boundaries, effective attachment settings, and preservation of existing Sessions. The parser-compatibility check also keeps the documented example within the pinned parser's syntax. The [converter tests](../test/configuration_tools.py) compare all supported source formats, check real Registry registrations, and verify rejected inputs and output paths.

## Multi-input policy semantics

Higher numeric priority wins under Strict. `round_robin` ignores stored priorities and gives ready inputs equal message turns. `fair` uses priority as both rank and per-round message quota. `weighted_random` uses priority as the input's weight for choices among ready Queues. The [Source selection contract](source-selection-contract.md) gives TOML examples and defines when draws advance.

Strict remains the default. Strict and RoundRobin accept priorities 0–255. Fair and WeightedRandom require 1–255. Specify the selection on a Source or in `[defaults.source_set]`. All four policies support `required` and `none` acknowledgment, `recover_from_log`, `allow_loss` and either supported receive backend. The C++ `SourceQueueSetDescriptor::_randomSeed` accepts the full `uint64_t` range. An otherwise exact registration retry with the seed omitted retains the recorded seed. In required mode reopening keeps the current random state. With `none`, reopening starts from the recorded seed.

Configured `allow_loss` uses Queue `ring_capacity` as a freshness window, returns exact gap ranges and keeps every accepted message in the log. It is independent of acknowledgment mode and can be mixed with recover-from-log inputs. See [the implemented delivery contract](public-runtime-admission.md#configured-allowed-loss) and [the runnable lesson configuration](../examples/primer/allowed-loss.toml).
