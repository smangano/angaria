# Producer-owned append, recovery and replay

**Current status — 0.4.39:** this producer-log implementation is the public message runtime's acceptance and replay authority. One Task shares its owner across outgoing writers; public Task claims authorize incarnations. See [public runtime admission](public-runtime-admission.md). Earlier step descriptions below are historical scope reports, not an alternative current engine.

Framework **0.4.34**, milestone step **4.32**, implements step 3 of the [independent messaging plan](recorded-unacknowledged-delivery-plan.md#implementation-steps-for-review). These are private storage primitives, not a new public Session or send/receive mode. The current public runtime and the seventeen [primer programs](primer.md) continue to use their existing protocol. Ring delivery, logical Queue credit, consumer progress, application acknowledgments and public admission follow in later steps.

Step **4.33**, framework **0.4.35**, adds private [recorded point-to-point endpoints](recorded-queue.md). It extends this storage API with cached `queue_sequence()` and explicitly live `poll_next(cursor)`. Live polling consumes one already validated record or validates at most one newly committed record after the cursor's cut is exhausted; independent cursor copies stay frozen. Ordinary `next()` and `capture()` retain their replay-cut behavior. Consumer progress with application acknowledgments and public admission remain later work.

A **producer stream** is one logical Task's append-only message log. Its **committed tail** is the atomic logical byte offset immediately after its last accepted record. The fixed profile reserves its file in advance. A producer configured for [segmentation](#on-demand-producer-segments) reserves space as it grows. Publication records and the data header use the [format-3 codecs](producer-log-format.md).

## On-demand producer segments

Framework **0.8.3** lets a recorded producer Task set `producer_log_segment_bytes` in its [TOML Task entry](configuration.md#tasks), or set `TaskDescriptor::_producerLogSegmentBytes`. Omit it for the fixed profile. Different producers in one Session can use different profiles. The Task's byte and record limits continue to bound its producer stream. Use fresh development Sessions with native Session format **5.6**.

In the segmented profile, the original producer log path is a 4 KiB **control file**. Its inode anchors the producer claim, Queue connections, replay cuts, and the atomic tail. Numbered extent files hold the records. A record fits entirely in one extent. For quantum `Q`, extent `n` covers logical offsets starting at `4096 + n * Q`. Its first 4 KiB hold an identity header, and the last extent can be shorter when the producer's byte budget ends. The configured producer byte limit covers the sum of logical file lengths. Capacity consumed through the tail includes segment headers and any space skipped at the end of a rotated segment. The logical tail of an empty stream remains 4,096.

The writer reserves the next extent under its existing producer claim. It writes and validates its header under a provisional name, then publishes the final name with a no-replace rename. A reader opens an extent only when a committed cut reaches its records. It validates the extent's size and its binding to the control inode and sealed producer identity. A rotation past unused space writes a checked padding marker at the old tail. The same release-store that accepts the next record makes that marker visible. Existing references continue to name the same bytes, and the reader pins its older mappings for borrowed payloads and frozen cuts.

After an interruption, a replacement validates the committed prefix first. A provisional file becomes eligible for cleanup when a later append needs that extent. A fully published extent beyond the tail can be reused after validation. An allocation or preparation error before the tail store leaves the accepted prefix unchanged. A missing or damaged committed extent fails the open or read. No timeout displaces the current producer claim, and established messaging never takes the Session administrative gate. Returning credit or acknowledging processing leaves recorded bytes available for replay. Reclamation remains a later step.

The fixed-profile mechanics below also describe the shared record encoding, acceptance, and replay contracts.

## Ownership and opening

The checked catalog owner supplies the Session/Task identity, exact catalog revision, native ABI profile, byte/count limits and frozen outgoing Queue identities. `ProducerLogOptions` copies that bounded Queue list. These primitives check the supplied context but do not look up schemas, load TOML, construct topology or validate application payload semantics. Those are upper-layer responsibilities before a prepared append reaches this layer.

`ProducerLog::create` is offline bootstrap with existing parent directories. It exclusively creates a data file and an owner file and physically reserves their full capacity. Linux uses `posix_fallocate`; macOS uses `F_PREALLOCATE` followed by `ftruncate`. There is no sparse-file fallback. Reservation failure rejects setup. Bootstrap must finish before resources are published to other processes; callers discard an incomplete unpublished staging directory after failure. It is not a concurrent Session factory.

`open_writer` takes a nonblocking native lifetime claim on the **actual data inode**, using a separate registered descriptor from the mapping descriptors. A second writer fails with `OwnershipBusy`, including another open in the same process or an alternate owner-file argument. Multiply linked files reject earlier with `IoError`, preserving the existing native single-link rule. A paused owner keeps its claim. No timeout displaces it. Fork handling closes the inherited claim descriptor in the child without unlocking the parent's claim; inherited endpoint calls fail with `WrongOwner`. The owning handle and its normal operations are confined to the opening thread.

Opening validates headers and fixed reservations, maps once, reserves a bounded local index, and validates every record through an acquired committed tail. The owner file is bound to the data file's device/inode identity as well as its logical Session/Task. Renaming a resource does not change that identity; copying or replacing individual files does. External changes, unlink/replacement of live resources and portable relocation are outside this native profile. Session bootstrap must retain the correct resource pair and sealed catalog for the stream's lifetime. There is no per-message path check to defend against those unsupported changes.

The owner file is 4,096 bytes:

| Offset | Bytes | Meaning |
| ---: | ---: | --- |
| 0 | 8 | `ANGAOWNR` magic. |
| 8 / 10 | 2 each | Format major/minor, 3.0. |
| 12 | 4 | Owner file length, 4,096. |
| 16 / 24 | 8 each | Session high/low identity. |
| 32 | 2 | Producer Task identity. |
| 40 | 4 | Native ABI profile. |
| 44 / 46 | 2 each | Synchronization revision 2; atomic width 8. |
| 48 / 56 | 8 each | Data-file device/inode identity. |
| 256 | 8 | Native atomic incarnation counter. |

Other immutable header bytes are zero. The incarnation counter starts at zero and advances before an opened writer can expose an ID. It advances even if the previous owner accepted nothing: an issued but unaccepted ID must never be reissued after restart. Exhaustion rejects opening rather than wrapping.

This refines the design's proposed two-image Task-control structure. This step persists exactly **one authoritative word**, the incarnation, so one qualified atomic control publication suffices. There is no multiword after-state to journal. Future parent/Task lifecycle fields must preserve their own consistency when integrated; this private primitive does not claim to implement them. The existing native atomic qualification and control-publication fence are reused.

## Append and accepted-ID retry

1. `next_publication_id()` issues an owner-local, nonwrapping sequence without writing the log or owner file. Gaps are permitted. New acceptances must use current-incarnation issued IDs in increasing order.
2. `append` resolves an already accepted ID first. Identical meaningful input returns its original reference, record ordinal and Queue sequence without another write, including when the log is full. Changed schema/format/flags, payload, Queue, schema reference or topology revision produces `Conflict`. A new attempt's sampled publication time does not replace an accepted record's time.
3. A new direct append checks identity, Queue membership, payload/header bounds and reserved count/byte capacity. It writes one complete immutable record with one Accepted destination. Record ordinals and Queue sequences continue across owner replacement. Input delivery timestamps, Queue context and prior publication identity do not become the new publication header; this layer constructs that header from the prepared message's schema, format, flags and payload plus the new ID/time.
4. A release-store of the record's end to the committed tail accepts it. All fallible preparation happens first. Reserved trivial index entries and Queue counters are installed without allocation afterward. The record remains immutable and the tail never decreases.

Normal issuance/append does no Session access, shared gate acquisition, filesystem read/stat/growth, mapping creation or heap allocation. It still performs bounded validation and copies the payload. Queue lookup depends on the bounded outgoing Queue list; ordinary new append does not scan retained records. Accepted-ID lookup uses a bounded ordered index and costs logarithmic work in its record count. File pages can still fault; this is not a latency or power-loss-durability guarantee.

Count or byte exhaustion returns `LogFull` before acceptance. A stopped/failed attempt before the tail store leaves an unaccepted suffix which a successor may overwrite. Neither recovery nor rejection truncates the file. A failure after acceptance but before returning a result is `OutcomeUnknown`; actor-owned `lookup(id)` or successor recovery resolves the accepted ID. An absent ID is settled only under this exclusive ownership, not by inspecting another live writer's possible in-flight request.

Recovery scans the committed prefix, checking complete record bounds, increasing initial publication IDs, consecutive record ordinals, admitted destination bindings and consecutive per-Queue sequences. A retry may refer to an earlier ID, and its retrying incarnation must follow the producer claim order. A malformed accepted prefix fails closed without lowering the tail. A reader which encounters a malformed newly committed range becomes unusable until reopened. The failure tests exercise process termination on a running host.

## Private Publishing profile

Step **6.2** adds a prepared all-destination append. The private caller supplies a set ID, its topology revision and its ordered Queue list. The producer validates all three against its bound set before allocating sequences or writing a record. It uses storage reserved at open for the largest bound set. The full ordered destination table and one payload become visible at the same tail store. A duplicate ID compares the endpoint, snapshot and immutable request and returns the existing reference. Each Queue remains independently ordered across direct and Publishing appends.

Opening a private log verifies its [required feature mask](producer-log-format.md#producer-file-prefix). Recovery validates every row of each committed Publishing record before advancing any of its derived Queue sequences. A read-only cursor may select one Queue's route per committed record, including an explicit skip when that Queue is absent. A selected delivery still checks the complete record, matching Queue sequence and schema. The set revision validates the Publishing snapshot. The Queue's own revision validates its direct records.

The caller prepares schema and credit for the entire set before calling append. Step 6.3 uses this path for [public all-destination Publishing](publishing-contract.md). Step 6.4 binds the acceptance policy to each set and records a full ordered outcome if at least one destination accepts. Rejected rows advance no Queue sequence and get no delivery hint. Readers skip them during Queue routing. The public runtime publishes accepted per-Queue hints after commitment. Routing falls back to the committed producer log when those hints are absent. Source acknowledgment, delivery loss and transport credit remain per Queue.

Step **6.5** adds an immutable retry record for newly accepted routes of an earlier partial publication. Its backward offset identifies the original record, which keeps the original header, payload and initial destination snapshot. A successful retry uses one record slot and enough bytes for its header, rows and padding. It advances only the newly accepted Queues. A retry with no newly accepted routes uses no slot or bytes.

The writer and each reader of a retry-capable log reserve two `size_t` index slots per configured record and reusable destination storage for the largest bound partial set. One index identifies original records in ID order and the other links each original to its committed retries. This keeps new ID admission and status lookup independent of a scan of unrelated history. Recovering a retry verifies the original boundary, the retained metadata, and that each newly accepted route is still rejected in the original with all preceding retries applied. The committed tail remains the acceptance authority.

## Borrowed and owning replay

`ProducerLogReader` uses a read-only mapping and acquire-loads the live tail through the native load-only atomic adapter. It validates the initial prefix at open. `capture()` checks only records appended since its last validation and returns a **replay cut**, a fixed committed boundary and record count bound to this Session, producer and file identity. Later acceptances are absent from that cut. Private `next(cursor)` walks physical records in append order, including retry records with the original header and borrowed payload. The private record's destination rows describe the acceptances of that record.

`view(reference)` accepts exact indexed committed boundaries. A structurally valid reference, reserved file bytes or a provisional suffix alone cannot make a record visible. A borrowed `PublicationRecordView` preserves its immutable `MessageHeader` and points into the reader's mapping; keep that reader alive while using it. Iteration does not invalidate earlier views because this profile never overwrites accepted records. Writer views similarly require the writer's lifetime. Handles cannot be moved to another thread for use.

`copy_record(reference, maxPayloadBytes)` returns an independent `OwnedPublicationRecord` containing the complete logical header, payload, the physical record's destination rows, ordinal, catalog revision and schema/topology references. It survives reader destruction and enforces the caller's payload budget. This storage record retains schema identity. The public [archive](public-runtime-admission.md#replay-export-and-inspection) binds the schema decoder when copying a message.

Public archive capture indexes the retry outcomes within each producer's frozen cut. Producer and schema cursors return each original publication once in original append order. A Queue cursor returns that Queue's accepted messages in Queue sequence order, including retries of older IDs. Each result owns the original payload and cumulative destination outcomes at the cut. The separate producer cuts preserve per-producer and per-Queue order without establishing a Session-wide total order or reproducing consumer processing order.

## Qualification and performance

[Functional tests](../test/test_producer_log.cpp) explain identity issuance, restart, retry/conflict, exhaustion, independent streams, frozen cuts, copying and misuse. The [independent worker](../test/producer_log_worker.cpp) pauses or is killed during partial materialization, after complete bytes but before the tail store, and after the tail store but before return. Readers must hide both precommit states and expose the committed state; replacement must recover that same boundary. These are actual mapped append operations. The private partial-materialization hook deliberately creates a provisional prefix before the complete codec write; it represents interrupted bytes, not a proof for every machine instruction.

The isolated [performance test](../test/test_producer_log_append_performance.cpp) runs in ordinary CI. For 64/256/1,024-byte payloads and initial histories H=0/128/1,024, it measures complete local ID issuance plus prepared append, incremental capture of 64 new records, borrowed replay, and cold writer recovery separately. H is the number of accepted records before the first timing block; subsequent blocks explicitly report their increasing starting counts. Warmup uses a separate stream. Every result is verified, with zero-allocation guards and separate diagnostic filesystem/mapping/gate counters plus positive controls. Reader calls include process/thread ownership checks; counters do not claim all system calls are absent.

Expected direction: established append and per-record replay work should remain independent of old history, while fresh-handle recovery grows with the prefix it must check. Recovery timing uses an already created stream and warm OS cache; it is not a cold-disk test. This step establishes a measured mapped-append baseline; it has no former equivalent implementation. The older byte-codec measurements remain a separate cost study. Timings are block means, not per-message latency percentiles, and hosted wall times have no flaky pass threshold. This is not delivered-message latency/throughput or a nanomsg comparison. Matched transport comparisons resume when the replacement delivery path exists. See [retained results and plots](../benchmarks/results/milestone-4-producer-log-append/README.md).

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DBUILD_TESTING=ON
cmake --build build --parallel 3
./build/angaria_tests --gtest_filter='ProducerLogTest.*'
ctest --test-dir build -R producer_log_append_performance --output-on-failure
```

## Reusing acquired live cuts

A finite-cut poll uses a boundary previously acquired by that reader. The reader retains its highest observed acquired boundary and rejects a supplied future integer as an invalid cut, so complete-looking uncommitted bytes cannot become delivery authority. New acquisitions validate bounds and monotonicity against both the indexed prefix and this observed watermark. Retained older cuts remain valid when another cursor indexes later records; they never expose data beyond their own boundary.

Live indexing returns its just-validated record view directly to the caller, avoiding a second decode. The index retains its existing bounded metadata rather than storing full historical views. Cold open/capture still validates the complete acquired suffix; ordinal, publication, Queue continuity and malformed-prefix fencing remain checked. The opt-in `producer_tail_acquisitions` and `producer_record_decodes` counters identify actual work and compile out of ordinary IPC builds. The [qualification plan](../benchmarks/results/milestone-5-reader-progress/README.md) keeps this optimization separate from performance claims until measured.
