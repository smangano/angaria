# Producer log format and private codecs

Milestone 4 step **4.31**, framework **0.4.33**, implements step 2 of the [independent messaging workstream](recorded-unacknowledged-delivery-plan.md#implementation-steps-for-review): local byte codecs for producer-log headers, cross-log references and immutable Publication records. The [protocol design](independent-messaging-protocol.md) assigns ownership and commit/recovery behavior.

**Current status — 0.8.5.** These codecs underlie the [public recorded runtime](public-runtime-admission.md), including disk-limited segments, [recorded retention](producer-log.md#recorded-retention-and-reclamation), explicit Publishing retry on bounded logs, and [bounded byte payloads](bounded-byte-payloads.md). Producer-owned append, recovery, and connection progress establish live acceptance and delivery. [Private codecs](../src/producer_log_format.h)

## Representation and boundaries

Integers use little-endian explicit widths. Times are signed 64-bit UTC nanoseconds with two's-complement encoding; zero and negative times are valid. Struct layouts, pointers, enum ordinals and host padding are never serialized. Reserved bytes and allocation padding are zero. File offsets are unsigned 64-bit values checked against overflow, host address limits and the owning producer's reservation.

The codecs operate on complete local snapshots or immutable committed bytes supplied by their caller. They never perform a plain read of a live atomic word. A parsed reference proves representation and log identity, not that it starts at a real record boundary or that the producer accepted it. Runtime code must establish the exact boundary, ownership, schema/Queue context and acquired committed range before exposing a message.

Successful codec operations allocate no heap storage. The encoder validates the request and output capacity before writing and touches only the planned record extent. Its input objects/spans must be disjoint from output. Decoder views borrow the input bytes; their owner must retain the complete buffer and not mutate it while using a view. These private views are not public incoming `MessageView` objects and do not infer decoding dependencies or create a delivery token.

## Producer file prefix

The reserved prefix is 4,096 bytes. Its first 256 bytes are immutable metadata. The storage code accesses the [native atomic control words](#recorded-retention-control) in separate 256-byte regions. A fixed producer file stores records beginning at byte 4,096. For a segmented producer, byte 4,096 is the start of the first segment in logical addresses.

| Offset | Bytes | Immutable field |
| ---: | ---: | --- |
| 0 | 8 | ASCII magic `ANGAPLOG`. |
| 8 / 10 | 2 each | Format major `3`, minor `3`. |
| 12 | 4 | Complete reserved prefix bytes, `4096`. |
| 16 / 24 | 8 each | Session identity high/low halves. At least one half is nonzero. |
| 32 | 2 | Nonzero producer Task ID. |
| 34 | 6 | Reserved zero. |
| 40 | 8 | Nonzero sealed catalog revision. |
| 48 | 8 | Total byte budget for bounded logs, including the prefix and any segment headers. For a disk-limited log, the largest 64-byte-aligned signed 64-bit logical end. |
| 56 | 8 | Record bound. An initial acceptance and a successful retry each use one slot. For disk-limited logs the format bound is derived from the logical end and the minimum record size. |
| 64 | 4 | Nonzero native ABI profile. |
| 68 | 2 | Synchronization revision `2`. |
| 70 | 2 | Atomic word width, `8` bytes. |
| 72 | 8 | Required feature mask `1` for direct-only, `3` for all-destination Publishing, or `15` for a producer with at least one Active partial set. Add `0x10` for bounded bytes, `0x20` for a segmented producer log, and `0x40` for disk-limited segmentation on direct-only producers. Bit `1` denotes producer-owned commit, bit `2` admits Publishing records, bit `4` admits the partial policy, and bit `8` admits retry records. |
| 80 | 8 | Optional features, currently zero. |
| 88 | 8 | Logical range start after the producer prefix, `4096`. |
| 96 | 8 | Segment size in bytes, including its header. Zero selects a fixed log and requires feature bit `0x20` to be clear. |
| 104 | 152 | Reserved zero. |

The logical end bound is a multiple of 64, fits the host's addressable range, and contains room for at least one 192-byte minimum record. Publication capacity cannot exceed `(logical_end - 4096) / 192`. Segment headers and rollover padding consume additional byte space. For disk-limited logs these fields constrain representation and arithmetic. Runtime storage grows as the filesystem permits. Retained records can belong to earlier claims of the same Task. The current incarnation lives in the owner file.

`decode_producer_header()` requires exactly the immutable 256 bytes. It rejects unsupported format/synchronization/feature encodings separately from malformed bytes. It permits a foreign nonzero ABI for offline inspection. `live_profile_compatibility()` separately requires equality with an already qualified native profile; decoding alone admits no live access.

Opening compares the decoded header with the expected sealed catalog profile before accessing records. The local codec can decode mask `7` for private fixtures. Public Active partial sets use the retry capability. Step 9.5 uses Session format 5.13 and producer log format 3.3. Pooled Binary payloads store references to immutable text in the [Session pool](text-pools.md). Recreate Sessions from earlier formats.

`validate_committed_tail()` checks that a previously acquired value is aligned to 64 and lies between `4096` and the logical end bound, inclusive. Recovery walks retained records and validates that the tail marks the end of a complete committed record.

## Producer segments

For a segmented log, `producer-N.messages.ang` holds the 4,096-byte prefix. Segment `K` resides in `producer-N.messages.ang.segment-K` and begins at logical offset `4096 + K * segment_size`, with zero-based decimal `K`. The file length is the smaller of the segment size and the bytes remaining in the budget. The writer allocates a segment on first use. Each file begins with a 4,096-byte immutable header.

| Offset | Bytes | Immutable field |
| ---: | ---: | --- |
| 0 | 8 | ASCII magic `ANGASEGM`. |
| 8 | 2 | Segment format version `1`. |
| 12 | 4 | Header bytes, `4096`. |
| 16 / 24 | 8 each | Session identity high/low halves. |
| 32 | 2 | Producer Task ID. |
| 40 | 8 | Sealed catalog revision. |
| 48 / 56 | 8 each | Producer control file device and inode. |
| 64 | 8 | Segment index. |
| 72 | 8 | Logical segment start. |
| 80 | 8 | Exact file length. |
| 88 | 8 | Configured segment size. |
| 96 | 8 | Total producer byte budget. |

The remaining header bytes are zero. A record lies entirely within an extent after that extent's header. If the previous committed tail leaves too little space in an extent, the writer places ASCII `ANSEGPAD` and the extent's exclusive logical end in the first 16 bytes of the skipped suffix. The new record begins after the next segment's header. At an exact extent boundary, the writer advances past the new header without a padding marker. The writer's single tail update commits the new record and any preceding padding. Readers validate the segment bindings and padding while scanning through a captured tail.

## Disk-limited index extents

`producer-N.messages.ang.index-K` holds historical lookup rows for disk-limited logs, with zero-based `K`. The fixed file length equals the configured segment size. Its 4,096-byte header uses the segment identity fields with magic `ANGAINDX` and the first one-based record ordinal at byte 72. The rows start at byte 4,096. Each contains five little-endian 64-bit words in order: producer incarnation, publication sequence, record start, exclusive record end, and Queue sequence. An extent holds `floor((segment_size - 4096) / 40)` rows. The ordinal determines the extent and row position.

The writer creates the index extent under a provisional name before exposing its final name. It materializes the index row before releasing the committed tail for the corresponding data record. Readers admit rows only after checking them against the immutable records in an acquired cut. Ordered publication IDs and references support exact historical lookups in the validated prefix. A row written beyond the committed tail has no effect on acceptance.

## Recorded retention control

The 4,096-byte producer prefix has the following aligned native 64-bit words. The retention values apply to the disk-limited profile with one outgoing reliable direct Queue and acknowledgment disabled. The topology determines eligibility when the Session seals. No new TOML setting is required.

| Offset | Word | Initial value and meaning |
| ---: | --- | --- |
| 256 | Committed tail | `4096`. Exclusive logical end of accepted data. |
| 512 | First retained ordinal | `1` for an eligible producer. The oldest available physical record ordinal and Queue sequence. |
| 768 | Removed payload count | `0`. Every zero-based payload extent index below this count has been unlinked. |
| 1024 | Removed index count | `0`. Every zero-based lookup index extent below this count has been unlinked. |

The retention words stay zero in other profiles. Remaining control bytes are reserved. The committed tail advances only on acceptance. The first retained ordinal advances only when an explicit reclaim publishes the new floor. It names the first record in a retained payload extent, so the index row at that ordinal supplies the logical start and first available publication ID. The single Queue's sequence equals the ordinal. Recovery seeds validation there without opening older files. It verifies that the referenced record is at an extent boundary and within the acquired tail. The index extent containing the first retained row always stays available.

The separate, stable `producer-N.messages.ang.retention` file provides the lifetime claim for reclamation. Readers acquire a shared fork-registered claim before reading the floor and hold it until their Source or archive releases its reader. The producer holds its existing single-writer claim and obtains an exclusive retention claim before changing the floor. Reclamation requires no Session administrative gate. Established messaging does not acquire the retention claim per operation.

The producer publishes the first retained ordinal with a native control store before unlinking any retired file. After each unlink, it publishes the corresponding removal count. The retained bound decides which names may disappear, while the removal counts track cleanup that could lag after interruption. A replacement accepts cleanup counts only within that bound. An interrupted call can reach either side of the floor store. Once published, the new floor governs replay and outcome lookup even if unlink has yet to start. Repeating cleanup treats an already-absent file as removed. These ordering guarantees cover process interruption on a running host.

Disk-limited allocated bytes count the producer control file and the reserved lengths of named payload and lookup index files. The count includes finalized extents prepared for the next append and any retired files awaiting unlink. In each sequence, the capacity query checks the first extent beyond the persisted removal count to account for an interrupted unlink. This estimate reports named file lengths. Filesystem availability is a separate advisory sample.

## Cross-log reference

A **log reference** identifies a Session and producer, and gives the logical start and exclusive end of a record. The referenced record supplies the producing claim and retains its offsets across Task replacement. The same reference encoding serves both producer log layouts.

| Offset | Bytes | Field |
| ---: | ---: | --- |
| 0 / 8 | 8 each | Session high/low halves. |
| 16 | 2 | Producer Task ID. |
| 18 | 2 | Reference encoding `1`. |
| 20 | 4 | Reserved zero. |
| 24 / 32 | 8 each | Record offset and exclusive end. |
| 40 | 8 | Reserved zero. |

The 48-byte codec binds both identities to the supplied producer header. Offset/end are 64-byte aligned, offset is at or after `4096`, end is within the producer byte budget, and the range is at least 192 bytes. Empty, reversed, overflowing and wrong-log references reject. Readers validate each indexed boundary before using a reference for live delivery or replay.

## Publication records

A record consists of a 128-byte prefix, ordered 32-byte destination rows, application payload bytes and zero padding to 64-byte allocation alignment. Table offsets are relative to the record. The stored record offset is a logical producer address.

| Offset | Bytes | Fixed field |
| ---: | ---: | --- |
| 0 | 4 | ASCII magic `ANPR`. |
| 4 / 6 | 2 each | Kind `1` initial publication or `2` retry. Encoding is `1`. |
| 8 | 8 | Complete record bytes including alignment padding. |
| 16 | 8 | Record's producer-file offset. |
| 24 / 32 | 8 each | Nonzero producer incarnation and sequence of the original publication. |
| 40 | 8 | Initial publication UTC timestamp for kind `1`. Retrying producer incarnation for kind `2`. |
| 48 | 8 | Catalog revision, equal to the producer header. |
| 56 | 8 | Exact schema-definition reference in the sealed catalog. |
| 64 / 66 | 2 each | Message type and payload-format wire code. |
| 68 / 72 | 4 each | Nonzero schema version and application flags. |
| 76 / 78 | 2 each | Publishing Queue Set ID, zero for direct send; acceptance-policy code. |
| 80 | 8 | Nonzero topology revision. |
| 88 | 4 | Destination row count, `1..65535`. Initial records carry the full snapshot. Retries carry only the rows newly accepted in that attempt. |
| 92 | 4 | Reserved zero. |
| 96 | 8 | Application payload byte count for kind `1`. Zero for kind `2`. |
| 104 | 8 | Record ordinal in `1..publication_capacity`. |
| 112 | 2 | Producer Task ID, equal to the producer header. |
| 114 | 6 | Reserved zero. |
| 120 | 8 | Reserved zero for kind `1`. Original publication's producer-file offset for kind `2`. |

Schema references are nonzero, at least `4096`, eight-byte aligned and within host address bounds. They belong to a different catalog file and are not bounded by the producer file's byte capacity. Runtime schema resolution remains required.

| Offset within destination | Bytes | Field |
| ---: | ---: | --- |
| 0 / 2 / 4 | 2 each | Queue ID, acceptance status, rejection reason. |
| 6 | 2 | Reserved zero. |
| 8 | 8 | Assigned Queue sequence or zero for rejection. |
| 16 | 8 | Enqueue UTC time or zero for rejection. |
| 24 | 8 | Reserved zero. |

Acceptance status codes are `1` Accepted and `2` Rejected. Accepted rows require nonzero Queue sequence within the producer publication capacity and reason `None`. Their timestamp may be zero or negative. Rejected rows require reason `QueueFull`, zero sequence and zero enqueue time. There is no accepted record with zero accepted destinations. Queue IDs are nonzero and unique.

Acceptance policies, payload formats and reason codes reuse the explicit [wire-code tables](../include/angaria/detail/wire_codes.h). An initial `AllDestinations` record requires every row Accepted and an initial `Partial` record requires at least one. Direct publications have one row and `AllDestinations`. Publishing representations have a nonzero set ID. Readers validate the complete ordered snapshot and advance only the accepted Queue sequences.

A retry requires the retry feature and `Partial` policy, with every row Accepted. The original offset is aligned, at or after `4096`, and strictly before the retry record. The retrying incarnation is at least the original publication's incarnation. The reader resolves the offset to an earlier committed initial record and verifies the publication ID, set, topology revision, schema reference, schema, format, and flags. The retry rows must extend still-rejected destinations in original snapshot order. The original supplies the payload and publication timestamp, while the retry rows supply the new Queue sequences and enqueue times.

For `D` destination rows and `P` payload bytes, the payload starts at `128 + 32*D` and total bytes are `align64(128 + 32*D + P)`. The minimum is 192 bytes. The plan includes the entire extent in producer reservation checks. Decoding requires exactly that extent, checks every destination and the canonical zero padding, and returns the payload span without copying it. The one-destination path initializes no uniqueness bitmap.

The private input/output uses the common `MessageHeader` value. An initial record stores the schema, format, publication ID and time, payload length, and flags. Input containing delivery-specific header fields rejects. Accepted destination context is stored in its row, and receive supplies consumer and dequeue context. The byte codec alone decodes a retry's physical record. Resolving its backward reference supplies the complete logical `MessageHeader` and payload.

Initial and retry records use `6` for OpaqueBytes, `7` for FIX TagValue, and `8` for SBE. The codec requires producer feature `0x10` for all three bounded formats. During live open and committed-prefix indexing, the runtime checks each original's schema reference, format and payload length against its sealed binding. A retry resolves the original and keeps its exact byte span. The retry's physical zero-length field continues to describe the retry record itself.

## Error and performance evidence

Malformed stored representations use `IoError`; unsupported format/encoding/capability or native-profile mismatch uses `UnsupportedPolicy`. Invalid encoder inputs use `InvalidArgument`. Exhausted publication ordinal/byte reservation uses `LogFull`; inadequate caller output uses `OutputBufferTooSmall`. Known encoding rejection leaves output unchanged. A syntactically valid record/reference is never a substitute for live commit evidence.

[Functional fixtures](../test/test_producer_log_format.cpp) independently construct golden bytes, including extreme identities, signed timestamps and empty payloads. They cover malformed/truncated/reserved fields, wrong log/catalog bindings, destination consistency, overflow/bounds, untouched rejection buffers and borrowed header/payload behavior. Ordinary local snapshots may be unaligned; live atomic alignment remains a separate runtime requirement.

The isolated [focused performance test](../test/test_producer_log_performance.cpp) runs the current codec in ordinary CI. For 64/256/1,024-byte payloads it checks complete logical results, matching payload/identity checksums, a borrowed payload pointing into the caller's buffer and zero allocations over warmed encode/decode cycles. A separate positive allocation calibration proves the counter is active. Nine timed blocks report median block-mean nanoseconds/cycle, codec cycles/second and all block values; these are component checks, not per-message latency quantiles or IPC capacity.

The [retained original codec study](../benchmarks/results/milestone-4-producer-log-codecs/README.md) compared the then-new buffered codec with the format-2 owning codec at its pinned source, before public admission. Its historical measurements and plots remain reproducible there. The current build removes that superseded codec and no longer keeps an old implementation solely as a timing control. [Public runtime qualification](public-runtime-performance.md) now measures delivered latency/throughput against nanomsg with recording and acknowledgment contracts labeled. Deterministic allocation/borrow guards fail CI; noisy wall time has no pass/fail threshold.

Run the focused test with:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --target angaria_producer_log_performance --parallel 3
./build/angaria_producer_log_performance --gtest_output=xml:build/producer-log-performance.xml
```

Step **4.32**, framework **0.4.34**, supplies [producer-owned mapped append, atomic acceptance and recovery/replay](producer-log.md), with separate failure and performance evidence. The byte codec alone cannot establish those guarantees. The [public admission contract](public-runtime-admission.md) now integrates these primitives with normal application messaging.
