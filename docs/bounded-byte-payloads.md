# Bounded byte payloads

Step **7.1** specified the recorded bounded-byte profile. Step **7.2**, framework **0.7.2**, implements it alongside fixed Binary delivery. A **bounded byte payload** is an application-owned sequence of bytes with a maximum length set by its exact registered schema. The application interprets the bytes. The [Milestone 7 plan](milestones/milestones-7-10.md#7-bounded-byte-payloads-and-endpoint-waits) schedules waiting and cancellation after bounded byte delivery.

## Schema identity and configuration

| Schema payload profile | Required message format | Definition | Accepted lengths |
| --- | --- | --- | --- |
| `FixedBinary` (default) | `PayloadFormat::Binary` | Ordered Fields with their compiled widths and value constraints. A Field list can be empty. | Exactly the compiled byte count. |
| `BoundedBytes` | `PayloadFormat::OpaqueBytes` by default, or [FIX TagValue or SBE](labeled-payloads.md) | Empty Field list and an explicit positive `max_payload_bytes`. | Zero through the registered maximum, inclusive. All byte values are valid. |

Add `_payloadProfile` (default `PayloadProfile::FixedBinary`) and an optional `_maxPayloadBytes` to the C++ `MessageDescriptor`. Use an absent maximum for `FixedBinary`. One `SchemaId` identifies one immutable definition, including its profile and maximum. Exact re-registration is idempotent. Changing either requires a new schema version. Registry snapshots, historical lookups, seal-time bindings and declaration checks on attach retain and compare these values. A Queue, Source or Publishing Queue Set can carry both profiles through the same registered catalog. Selection is by the full schema type and version in the message header.

TOML `config_version = 3` keeps version 2's Field syntax and admits `payload_profile = "bounded_bytes"` and `max_payload_bytes` on `[[messages]]`. The default is `fixed_binary`. A bounded-byte declaration can omit `fields` or supply an empty list. Versions 1 and 2 keep their current keys for fixed schemas. Both TOML and programmatic registration use the same descriptor validation. Require a maximum that fits the common positive signed 64-bit TOML integer range, the native size type and the absolute one-destination record size after framing. Every actual append also checks its complete record size against the applicable producer reservation. Registering a maximum reserves schema metadata, with payload storage charged at the length actually accepted.

## Send, publish and retry

The caller supplies a `MessageView` with the exact `SchemaId`, the schema's format label, and the actual byte span. `_payloadBytes` must equal the span length. Acceptance supplies the same authoritative publication and destination metadata as [direct recorded send](direct-publication.md) or [Publishing](publishing-contract.md). Use recorded `RecoverFromLog` or `AllowLoss` and either processing acknowledgment mode. Credits account for messages. The producer log accounts for encoded bytes and records. The existing publication owns one immutable payload for all accepted destinations.

| Condition | Result |
| --- | --- |
| Header byte count disagrees with the span | `InvalidArgument`. |
| Known format disagrees with the exact admitted schema profile | `UnsupportedPolicy` for a fresh request. |
| Fresh request exceeds its bounded-byte maximum | `PayloadTooLarge` as an operation error before checking credit or reserving an append. No Queue sequence, transport credit, append or destination acceptance changes. The buffered overload reports the operation error through its existing error field. |
| A valid request hits transport credit pressure | Existing `QueueFull` and All/Partial destination outcome rules. |
| The complete record will exhaust the producer's reserved bytes or record count | `LogFull`. |
| Malformed schema at registration | `InvalidArgument` in C++ and `InvalidConfiguration` for a TOML declaration. |

Check ownership, output buffer requirements and request shape, including header and span agreement. Then look for an already accepted ID before applying fresh-request schema, size, credit or log limits. An exact repeat returns the retained result. A different schema reference, format, meaningful flags, endpoint, destination snapshot, length or payload byte yields `Conflict`. Equal prefixes with different lengths differ, including when the proposed new length would be oversized for a fresh publication. `PayloadTooLarge` applies to a fresh attempt and is never a persisted destination reason. Process interruptions retain the existing acceptance and `OutcomeUnknown` lookup rules.

Explicit Partial retry uses the original accepted record and extends its destination outcomes. The retry supplies destinations, and uses the original publication ID, time, schema and complete byte span. Verify the original record against its exact sealed schema before using it. A retry record's own empty physical payload is distinct from an original publication carrying zero application bytes.

## Native admission and record formats in Step 7.2

The layout below records the original generic opaque-byte profile. Use the [current native format](mapped-format.md#schema-definition-body) for the new label selector and [the label contract](labeled-payloads.md) for its record codes.

Step 7.2 uses fresh development Sessions. Adopt native Session format **5.1** and require the bounded-byte schema capability `0x20`, making the public required mask **0x3f**. Set the capability at Session creation, before any declarations. Run the compatibility check before recovery or mutable access. Use a single current schema decoder.

The immutable Schema body keeps its 88-byte prefix. Offsets below are relative to that body. Read the profile before interpreting its associated words. Validate the canonical body, including its text ranges and absent fields, before exposing the definition.

| Offset | Field | `FixedBinary` (profile 0) | `BoundedBytes` (profile 1) |
| ---: | --- | --- | --- |
| 66 | u16 profile | `0` | `1` |
| 72 | u64 profile value | Canonical Field array reference, zero for an empty list | Positive maximum payload byte count |
| 80 | u64 Field count | Count of Field IDs | Zero |

Use connection format **5.1**. The primary exact-size word at offset 128 carries the compiled size for a FixedBinary primary schema and zero for a BoundedBytes primary schema. Zero is also a valid fixed width, so endpoint checks use the admitted profile. Bind every schema's exact ID and reference, profile, format and fixed width or maximum into endpoint setup and connection fingerprints. Build a shared validation description from the sealed catalog for send, receive and archive preparation. The design keeps Source progress **3.0** and synchronization revision **2**.

The producer header remains **3.0**. Require producer capability `0x10` on a producing stream whose sealed catalog permits bounded bytes. Check it against the catalog and supported bits before scanning or recovering the stream. Native Publication encoding **1** already carries a format code and actual count. Assign `OpaqueBytes` code **6** in the native and portable format tables. Codes **1–5** retain their meanings. The native codec requires the producer capability for code 6 in both initial and retry records. Native initial records use checked `128 + 32 × destinations + actual payload bytes`, rounded up to a multiple of 64. Retry framing and references stay in the existing representation. Validate the schema reference, format and actual byte bound before using a committed record to rebuild delivery or retry indexes, expose a delivery, or return a record through replay. Treat a stored schema or length mismatch as `IoError`.

Portable record encoding **1** already frames the exact count as `80 + actual payload bytes`. Add code 6 to its recognized formats without changing the header or field interpretation. A reader that lacks the code rejects it as an unknown format. Structural record and capture readers enforce their own record and aggregate limits. Schema-aware operations additionally enforce the exact profile using matching Session definitions. [Native Publication records](producer-log-format.md#publication-records) · [Portable records](message-record.md#encoding-version-1) · [Capture and inspection](capture-inspection.md)

## Receive, copy and inspect

Receive exposes the exact span, without record alignment padding. Existing acknowledgment, release, gap, transport credit and borrow lifetimes apply. `copy_message(limit)` keeps the full observed message header, bytes and exact schema context independently of the source borrow. Apply the copy limit to the actual payload size. Retain immutable schema context at binding time so an opaque send or receive can use profile, format and size checks without per-message allocation, payload decoding or extra byte scanning. Same-ID comparison still reads the full payload when required.

Archive capture, replay and flat capture export return the actual bytes and count. Keep the catalog with a flat capture for schema-aware inspection. The inspector can display the exact schema, opaque format and actual length under its text budget. Typed `BinaryPayloadCodec`, `Message::decode` and portable typed decode reject the opaque profile. Archives use independent encoded-record, count, storage and inspection limits. A registered maximum can exceed an archive's available budget while individual shorter records fit. [Copy and delivery lifetime](api.md#messages-and-receive-events) · [Archive limits](../include/angaria/log.h)

## Step 7.2 qualification

The [qualification report](../benchmarks/results/milestone-7-bounded-bytes/REPORT.md) records the implemented profile's results and the retained native evidence.

| Review gate | Evidence to collect during implementation |
| --- | --- |
| Registration and storage | Exercise C++ and TOML defaults, explicit profile, valid and malformed bounds, Field/profile conflicts, same-ID registration conflict, and mixed schemas after sealed attach. Use independent bytes for both Schema body variants, version and capability rejection before recovery, malformed profile/max and wrong connection binding. Preserve the existing fixed Binary payload and portable format-code goldens. |
| Publication and delivery | Verify zero, one, odd lengths, max−1, max and max+1, embedded zero and high bytes, and lengths on both sides of a complete record alignment boundary. Exercise malformed header, wrong format, true Queue pressure and `LogFull` separately. Verify both acknowledgment modes, Source selection with mixed schemas, release/copy lifetime, exact repeated IDs, changed last bytes and equal prefixes at different lengths. |
| Publishing and recovery | Exercise All and Partial with a credit-starved route, explicit retry of the original after producer replacement, per-Queue order and frozen replay cuts before and after retry. Interrupt before and after commit. Reject corrupt stored lengths or schema references before exposing delivery, retry outcomes or any affected record through an archive. |
| Capture and primer | Round-trip exact bytes and length through native replay, portable capture and catalog-aware inspection. Verify that record and copy budget errors remain separate from the schema cap and typed decoding rejection. Add a runnable public primer lesson for configuration, a short and a maximum-length send, oversize handling, and copying or replaying opaque bytes. |

On macOS ARM64 and Linux ARM64, compare rebuilt **0.7.1** with the implementation on the established fixed Binary direct-send workload in both acknowledgment modes, including the 64-credit Required tail. Retain a two-destination fixed Binary control for shared Publishing dispatch. Expect comparable verified throughput, delivery p99 and warmed operation costs on those controls. A constant-width 256-byte case through both new-runtime profiles isolates the new profile's dispatch cost from changing the workload.

Run a separate bounded-byte test with a deterministic mixed-length schedule, such as **64, 129, 511 and 1,024 bytes**. Use the same sequence of actual lengths and content with Angaria and pinned classic nanomsg, verifying lengths and bytes at every expected consumer. Extend or reuse the benchmark harness with per-message spans and retained length schedules. Existing fixed-width adapters define and verify one width per run. Measure verified completed messages/s and delivery p99 with separate labels, including per-length tails and actual native log bytes. Add a focused two-destination bounded-byte Publishing check and measure native Partial retry separately. Include acknowledgment tails where applicable, with recorded guarantees and the profile labeled in the report. Preserve all attempts using the [benchmark archive policy](../benchmarks/results/README.md).
