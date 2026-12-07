# Native Session format 5.13

Step **9.5** introduced native Session format **5.13**. The current runtime uses this format with synchronization revision **2** and required-feature mask **0xff**. Session creation sets the Source readiness **0x40** and Queue credit waiting **0x80** layout capabilities, including for Spin. Create fresh development Sessions with matching programs and libraries. [Public runtime guide](public-runtime-admission.md)

Queue definitions store an additional eight-byte ephemeral payload bound at offset 80 and use delivery code 3 for Ephemeral. An active ephemeral Queue leaves its fixed Queue ring pointer and slot count at zero. Its payloads, slot counters and consumer progress live in separately shared memory. [Ephemeral Queue lifecycle](ephemeral-queue.md)

## Superblock

A **SuperBlock** is the fixed 4,096-byte header that identifies the Session, its format and native ABI, administrative storage limits, fixed sections, and recovery/publication control words. It is serialized field by field; a C++ `struct` is never persisted directly. See [mapped_format.h](../include/angaria/detail/mapped_format.h), [mapped_superblock.cpp](../src/mapped_superblock.cpp), and [the glossary](glossary.md).

## Representation and files

Integers are fixed-width little-endian values in eight-bit bytes. Native atomics require the qualified host ABI and aligned mapped synchronization words. Immutable records and their ownership/reference bounds are checked before exposure; an offset alone proves neither commitment nor message delivery.

| File | Owner and purpose |
| --- | --- |
| `session.ang` and coordination/Task claim files | Administrative Registry, Task diagnostics, topology, setup seal, and administrative redo/recovery. |
| `producer-N.messages.ang` and `producer-N.owner.ang` | One producer log and issuer per Task. All its outgoing recorded Queues share this owner. The message file holds the committed tail and, where applicable, the retained-history words. Its fixed layout also holds the records. |
| `producer-N.messages.ang.segment-K` | A segmented producer's zero-based segment K, reserved on first use. |
| `producer-N.messages.ang.index-K` | A disk-limited producer's zero-based lookup index extent K, reserved on first use. |
| `producer-N.messages.ang.retention` | A stable claim inode for eligible producers. A shared claim protects a Source or archive for its lifetime. Reclaim requires an exclusive claim. |
| `text-pools.ang` | Session-wide immutable strings and symbols. Created during Session setup if at least one corresponding capacity is positive. |
| `queue-N.transport.ang` | Fixed Queue descriptor hints, returned credit, incarnation and acknowledgment hints. Accepted bytes remain in the producer log. |
| `source-N.progress.ang` | One Source owner, scheduler and pin, with separate input rows; required mode adds receipt ledgers, while None also reserves gap rows and rare loss-settlement images for AllowLoss. |

Ordinary messaging never appends to `session.ang`. Its thirteen fixed sections retain Task/topology/schema indexes and administrative reservations. Administrative ring metadata is not the established transport ring. Message acceptance, Source pins, and processing receipts are not old Session-journal records.

## Admission fields

Offsets in this table are absolute bytes in the SuperBlock:

| Offset | Width | Meaning |
| --- | --- | --- |
| 8 / 10 | u16 each | Major **5**, minor **13**. |
| 12 | u32 | SuperBlock bytes, **4096**. |
| 16 / 24 | u64 each | Session identity halves. |
| 32 | u64 | Administrative `max_log_bytes`. |
| 50 | u16 | Synchronization revision **2**. |
| 52 | u32 | Qualified native ABI profile. |
| 56 | u64 | Required features. The public profile requires **0xff**. |
| 72 | u64 | Committed Session-definition reference. |
| 112 | u64 | Session-ready flag. |
| 120 | u64 | Applied administrative generation. |
| 184 | u64 | Catalog seal revision; zero means setup remains mutable. |

The metadata-only framing profile `0x23` is used by codec and administrative fixtures. Public attachment also requires recorded delivery, Source progress, allowed loss and both notification layouts. Native Session compatibility checks run before recovery or mutable access. Earlier format versions or a public header missing required capabilities fail attachment with `IoError`.

The Session-definition immutable body has a **144-byte fixed prefix**. Its effective acknowledgment default is u16 at body offset **12**; `producer_log_bytes` and `producer_log_publications` are u64 at body offsets **128** and **136**. Descriptor string slices follow that prefix. A Source-definition body's u16 at **70** stores acknowledgment: **1 = required**, **2 = none**. These are body-relative offsets, not file offsets. [Session metadata](../src/session_metadata.cpp) and [topology metadata](../src/topology_metadata.cpp) own the remaining canonical field layouts.

The immutable Task body has a **96-byte fixed prefix**. The producer profile at body offset **68** is u32. Its valid values are **0** for bounded recording and **1** for disk-limited recording. Optional producer log byte limit, record limit, and segment size are u64 at body offsets **72**, **80**, and **88**. Zero encodes an absent setting. Bounded producers inherit missing limits and use a fixed file when segment size is absent. Disk-limited producers require a segment size and omit both cumulative limits. Canonical name and documentation slices follow the prefix. Sealing binds the profile and effective values to the producer-log header and outgoing Queue and Source reservations. [Task codec](../src/session_metadata.cpp) · [Effective settings](configuration.md#tasks)

## Schema definition body

The immutable Schema body has an **88-byte fixed prefix**. Its declared type and version identify one exact schema. Offsets below are relative to the beginning of that body. References contain absolute file offsets.

| Offset | Width | Fixed Binary | Bounded bytes |
| ---: | --- | --- | --- |
| 64 | u16 | Message type | Message type |
| 66 | u16 | Profile code `0` | Profile code `1` |
| 68 | u32 | Schema version | Schema version |
| 72 | u64 | Field array reference, or zero for an empty array | Positive maximum payload length in bytes |
| 80 | u64 | Field count | Format selector. Zero for generic opaque bytes, `7` for FIX TagValue, `8` for SBE. |

The decoder reads the profile before interpreting the next words. A nonempty fixed-Binary Field array starts at byte 88 of the body and retains each full u32 Field ID in order. A bounded byte body starts its text slices at byte 88. The same canonical text and allocation-padding rules apply to both profiles. Stored unknown profiles, invalid maxima, unsupported bounded format selectors, and malformed slices return `IoError`. [Schema codec](../src/schema_metadata.cpp) · [Labeled byte contract](labeled-payloads.md)

## Scalar Field attributes

A logical Field stores its attributes immediately after its 88-byte fixed prefix. The first u16 stores attribute encoding `1` and the next u16 stores the kind. Format 5.10 assigns `5` to Date, `6` to Time, `7` to DateTime, `8` to Timestamp, `9` to Duration, `10` to Sequence, and `11` to GUID. Existing bit-field kind `2` now also admits sizes 16 and 32 with the byte-array base. Time uses Field base code `27`. A Duration's unit is identified by its existing Field base code.

| Attribute-relative byte | Valid values |
| ---: | --- |
| 4 | Date shape `0` calendar date, `1` year/month, `2` year, `3` month/day. |
| 5 | Time notation `0` 24-hour, `1` 12-hour. |
| 6 | Time, DateTime or Timestamp zone `0` UTC, `1` recorded offset. |
| 7 | Reserved zero. |

Bytes unused by the selected kind must be zero. The decoder validates the kind, storage base, options and fixed size before exposing the definition. [Scalar wire layouts](scalar-formats.md) · [Field codec](../src/schema_metadata.cpp)

## Compound Field attributes

Compound Fields use the byte-array base with code `23`. The ordinary logical attribute header still uses encoding `1`, with kinds `12` for Array, `13` for Tuple, and `14` for RepeatingGroup. Bytes 4 through 7 of the attributes are zero. The width declared in the fixed prefix must match the width derived from the child definitions.

| Attribute-relative byte | Width | Meaning |
| ---: | --- | --- |
| 8 | u32 | Array element count, zero for a tuple, or maximum group row count. |
| 12 | u32 | Number of child Field IDs. Arrays have one child. Tuples and groups have at least one. |
| 16 onward | u32 each | Ordered child Field IDs. These are immutable Registry identities. |

The complete attribute block has `16 + 4 × child count` bytes. Registry registration requires each child to exist before its parent. Layout validation recomputes widths, checks the complete resolved graph, and rejects missing, cyclic, oversized, or excessively nested definitions. [Compound wire layouts](compound-fields.md#wire-layout-and-validation) · [Field codec](../src/schema_metadata.cpp)

## Pooled text attributes

Symbol and UTF-8 string Fields use logical encoding 1 with kind codes 15 and 16. They use Field base codes 24 and 25 respectively. In their 16-byte attribute block, bytes 4–7 and 12–15 are zero, and the u32 at byte 8 is the positive per-Field limit. A Symbol measures Unicode scalar values and has a four-byte reference. A UTF-8 string measures payload bytes and has an eight-byte reference. See the [pool layout and lifetime contract](text-pools.md#native-layout).

## Optional Field constraints

A Field's u16 flags at body byte 66 use bit 0 for logical attributes and bit 1 for optional constraints. The existing Field prefix, text slices and logical attributes retain their layouts. If bit 1 is present, pattern bytes and unit bytes follow the logical attributes in that order, followed by this 32-byte footer.

| Footer-relative byte | Width | Meaning |
| ---: | --- | --- |
| 0 | u16 | Constraint encoding version 1. |
| 2 | u16 | Presence mask. Bit 0 is minimum, bit 1 maximum, bit 2 pattern, and bit 3 units. |
| 4 | u32 | Reserved zero. |
| 8 | u64 | Minimum bound bits. |
| 16 | u64 | Maximum bound bits. |
| 24 | u32 | Pattern length in UTF-8 bytes. |
| 28 | u32 | Unit label length in UTF-8 bytes. |

Unused slots and lengths are zero. The Field representation determines whether numeric slots store signed two's-complement, unsigned integers or IEEE 754 doubles. Native float32 bounds store the exactly promoted float32 value. The pattern presence bit distinguishes an absent rule from an empty pattern. Field width and Binary payload bytes are independent of the constraints footer. [Field rules and compatibility](field-operations.md)

## Administrative commit and the seal

The global journal handles Registry/Task/topology administration. Its current transaction subtype is Registry and its redo operation is absolute `WriteRange`. Retired message-record kinds 9/10 and legacy compact claim/loss commands are rejected, including persisted intents, before applying writes; malformed committed evidence is retained for diagnosis.

Under the administrative gate, first operational admission validates the complete catalog and initializes all required message resources. A fixed-state administrative transaction then records its definition revision at byte 184. After that commit, resource paths and definitions remain fixed; attaching replacement Tasks changes lifecycle diagnostics, not the catalog revision. Reopening sealed resources validates their bindings and never deletes/recreates them.

## Messages and consumer progress

The [producer-log format](producer-log-format.md) defines immutable accepted Publications, per-Queue destination sequences and atomic committed-tail cuts. The [producer log](producer-log.md) and [Queue](recorded-queue.md) implementations supply append, recovery, bounded discovery, and replay. Connection format **5.3** records the schema count at byte **184** and its canonical fingerprint at **192**. It records the Source wait policy at **226** and uses the native readiness word at **1024** for Linux `eventfd`. Reliable EventFd connections use the separate producer credit word at **1280**.

The [consumer progress format](recorded-acknowledged-progress.md) has its own reserved operation images and receipt rows. Its selected operation commits processing progress independently of the producer log and returned credit. All inputs of a Source bind one shared progress-3.0 file. Acknowledgment-free Sources reserve no receipt ledger and use no ordinary per-message image writes. Loss-enabled bindings also reserve gap rows and rare notification/anchor-settlement images. Required mode has one global pin and separate input/group rows. The producer-log header uses **3.3**. Publication and cross-log references retain encoding **1**. Producers with the bounded-byte capability can record the opaque payload format.

Bounded producer byte and record limits are configured separately from administrative storage. Disk-limited producer headers require feature `0x40` alongside the segmented capability and use canonical address and ordinal bounds derived from signed native file offsets. Persisted index and payload files grow on demand, and bounded windows enter the runtime working set. Acceptance advances the committed tail.

An eligible disk-limited producer can explicitly reclaim whole payload and index extents under the separate retention claim. Its aligned control words at bytes **512**, **768**, and **1024** record the first retained ordinal, removed payload count, and removed index count. The producer publishes the retained ordinal before unlinking. Returning credit leaves accepted records available for replay until an explicit reclaim advances that floor. The retained controls qualify process interruption on a running host. Online resource replacement, foreign-ABI reading, and power-loss recovery remain outside the admitted profile. [Producer-log retention layout](producer-log-format.md#recorded-retention-control)

The retired layout and historical performance data remain available at [the pre-admission revision](https://github.com/smangano/angaria/blob/b4ec8ae/docs/mapped-format.md); those byte layouts are not readers maintained by the current runtime.
