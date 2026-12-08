# Producer-owned append, recovery and replay

**Current status — 0.8.5.** The producer log is the [public runtime](public-runtime-admission.md)'s acceptance and replay authority. One Task shares its owner across outgoing writers. Public Task claims authorize incarnations. Recorded Tasks can use fixed reservation, [bounded segments](#on-demand-producer-segments), or the [disk-limited profile](#disk-limited-recording). An eligible disk-limited producer also supports [explicit prefix reclamation](#recorded-retention-and-reclamation).

Framework **0.4.34**, milestone step **4.32**, implements step 3 of the [independent messaging plan](recorded-unacknowledged-delivery-plan.md#implementation-steps-for-review). These are private storage primitives, not a new public Session or send/receive mode. The current public runtime and the seventeen [primer programs](primer.md) continue to use their existing protocol. Ring delivery, logical Queue credit, consumer progress, application acknowledgments and public admission follow in later steps.

Step **4.33**, framework **0.4.35**, adds private [recorded point-to-point endpoints](recorded-queue.md). It extends this storage API with cached `queue_sequence()` and explicitly live `poll_next(cursor)`. Live polling consumes one already validated record or validates at most one newly committed record after the cursor's cut is exhausted; independent cursor copies stay frozen. Ordinary `next()` and `capture()` retain their replay-cut behavior. Consumer progress with application acknowledgments and public admission remain later work.

A **producer stream** is one logical Task's append-only message log. Its **committed tail** is the atomic logical byte offset immediately after its last accepted record. The fixed profile reserves its file in advance. A producer configured for [segmentation](#on-demand-producer-segments) reserves space as it grows. Publication records and the data header use the [format-3 codecs](producer-log-format.md).

## On-demand producer segments

Framework **0.8.3** lets a recorded producer Task set `producer_log_segment_bytes` in its [TOML Task entry](configuration.md#tasks), or set `TaskDescriptor::_producerLogSegmentBytes`. Omit it for the fixed profile. Different producers in one Session can use different profiles. In the bounded segmented profile the Task's byte and record limits continue to bound its producer stream.

Each rotation puts file creation, reservation and mapping on the first send to a new segment. The segment size changes how often that work occurs and how much disk space each reservation consumes. The slowest sends can also occur inside a segment when the writer first touches mapped pages. Compare delivery latency, throughput and rotation stalls on your intended platform and filesystem. [Run the segment-size sweep](public-runtime-performance.md#tune-producer-segment-size)

In the segmented profile, the original producer log path is a 4 KiB **control file**. Its inode anchors the producer claim, Queue connections, replay cuts, and the atomic tail. Numbered extent files hold the records. A record fits entirely in one extent. For quantum `Q`, extent `n` covers logical offsets starting at `4096 + n * Q`. Its first 4 KiB hold an identity header, and the last extent can be shorter when the producer's byte budget ends. The configured producer byte limit covers the sum of logical file lengths. Capacity consumed through the tail includes segment headers and any space skipped at the end of a rotated segment. The logical tail of an empty stream remains 4,096.

The writer reserves the next extent under its existing producer claim. It writes and validates its header under a provisional name, then publishes the final name with a no-replace rename. A reader opens an extent only when a committed cut reaches its records. It validates the extent's size and its binding to the control inode and sealed producer identity. A rotation past unused space writes a checked padding marker at the old tail. The same release-store that accepts the next record makes that marker visible. Existing references continue to name the same bytes, and the reader pins its older mappings for borrowed payloads and frozen cuts.

After an interruption, a replacement validates its retained committed records first. A provisional file becomes eligible for cleanup when a later append needs that extent. A fully published extent beyond the tail can be reused after validation. An allocation or preparation error before the tail store leaves accepted records unchanged. A missing or damaged retained extent fails the open or read. No timeout displaces the current producer claim, and established messaging never takes the Session administrative gate. Returning credit or acknowledging processing leaves recorded bytes available for replay until eligible history is explicitly reclaimed.

## Disk-limited recording

Framework **0.8.4** adds `producer_log_disk_limited = true` with `producer_log_segment_bytes` on a recorded producer Task. The option supports reliable direct Queues with acknowledgment disabled on their Sources. Those Queues keep their configured credit limits. The filesystem governs cumulative storage growth. Create a fresh Session using the [current native format](mapped-format.md) and producer log format **3.3**.

Writers prepare a fixed-width ordinal index row on disk before the producer tail release. Each writer or reader keeps two payload extent mappings and two index extent mappings as its cache. A Source can hold one candidate per input and the delivered record until the next receive. A private record view holds its extent lease when needed. This bounds the working set by the configured segment size and active topology as more history accumulates. Owning copies held by the application and the operating system's filesystem cache have separate lifetimes.

Append uses the cached latest publication ID to avoid history lookup for a fresh ID. Older IDs and offsets use the ordered index. Replacement validates the committed prefix sequentially with the same bounded mapping cache. Archive capture validates its bounded committed cut, and cursors stream that cut using the on-disk index. Any index rows beyond the committed tail are ignored and can be replaced by a later append. [Index encoding and commit rules](producer-log-format.md#disk-limited-index-extents)

Target filesystem and quota exhaustion during allocation report `LogFull`. Existing committed data and Queue credit remain usable. An encoded record too large for the configured segment reports `PayloadTooLarge`. The disk-limited capacity query reports used bytes and records, reserved file bytes, and an advisory estimate of available filesystem bytes. [Capacity API](api.md#producer-log-capacity) · [Runnable example](primer.md#29-keep-the-queue-small-as-the-recording-grows)

## Recorded retention and reclamation

Step **8.5** supports explicit reclamation for a disk-limited producer with a single reliable direct Queue and an acknowledgment-free Source. Call `QueueWriter::recorded_retained_range()` to read the inclusive publication and Queue sequence bounds. Pass the highest Queue sequence whose history the application can discard to `QueueWriter::reclaim_recorded_prefix()`. The writer rejects a cutoff above returned Queue credit. Credit records delivery progress. The application decides how much processing history it still needs.

Reclamation removes whole leading payload extents and any index extent containing only expired rows. It keeps the extent containing the first ineligible record, or the newest record's extent if all records are eligible. The returned range shows the actual result after rounding to the extent boundary. The call preserves logical offsets and Queue sequence numbers for all retained records. Producer IDs and Queue sequences continue forward after reclaim and replacement.

An eligible Source or captured archive keeps a shared claim on the producer's `.retention` file throughout its lifetime. An archive cursor retains its capture, and a Source retains its delivered borrow until its next receive or close. Reclaim requires an exclusive claim and returns `OwnershipBusy` when a reader holds one. Close the Source and release captures and their cursors before reclaiming. Owning copies survive release. The claim is acquired at reader open or reclamation, outside the ordinary send and receive paths.

The first retained ordinal is the **retention floor**. The producer publishes the floor before removing files. A replacement can recover from a published floor even when every expired file is still present. A subsequent reclaim call completes interrupted cleanup and can use cutoff zero to keep the current floor. `_reclaimedBytes` reports the sum of files this invocation actually unlinked. The filesystem may make space available on its own schedule.

A replacement Source starts at the first retained Queue sequence and may redeliver retained records whose credit was already returned. A new archive captures the retained range. After expiry, an ID older than the first retained publication returns `HistoryUnavailable` through lookup or an exact send retry. The outcome is unknown for that range, including unused IDs between earlier acceptances. An absent ID inside the available range is still a known rejection. [Reclamation control words](producer-log-format.md#recorded-retention-control) · [Public API](api.md)

The fixed-profile mechanics below also describe the shared record encoding, acceptance, and replay contracts.

## Ownership and opening

The checked catalog owner supplies the Session/Task identity, exact catalog revision, native ABI profile, byte/count limits and frozen outgoing Queue identities. `ProducerLogOptions` copies that bounded Queue list. These primitives check the supplied context but do not look up schemas, load TOML, construct topology or validate application payload semantics. Those are upper-layer responsibilities before a prepared append reaches this layer.

`ProducerLog::create` is offline bootstrap with existing parent directories. It exclusively creates and physically reserves the owner file and either the full fixed data file or the segmented control file. Linux uses `posix_fallocate`. macOS uses `F_PREALLOCATE` followed by `ftruncate`. Reservation failure rejects setup. Bootstrap finishes before other processes can open these files, and callers discard an incomplete unpublished staging directory after failure.

`open_writer` takes a nonblocking native lifetime claim on the **actual data inode**, using a separate registered descriptor from the mapping descriptors. A second writer fails with `OwnershipBusy`, including another open in the same process or an alternate owner-file argument. Multiply linked files reject earlier with `IoError`, preserving the existing native single-link rule. A paused owner keeps its claim. No timeout displaces it. Fork handling closes the inherited claim descriptor in the child without unlocking the parent's claim; inherited endpoint calls fail with `WrongOwner`. The owning handle and its normal operations are confined to the opening thread.

Opening validates the headers and file sizes, then validates every retained record through an acquired committed tail. Bounded profiles reserve their local index at open, and disk-limited readers validate using their extent caches. The owner file is bound to the data file's device/inode identity as well as its logical Session/Task. Renaming a resource preserves that identity. The original control and owner resources and sealed catalog remain in place for the stream's lifetime.

The owner file is 4,096 bytes:

| Offset | Bytes | Meaning |
| ---: | ---: | --- |
| 0 | 8 | `ANGAOWNR` magic. |
| 8 / 10 | 2 each | Format major/minor, 3.3. |
| 12 | 4 | Owner file length, 4,096. |
| 16 / 24 | 8 each | Session high/low identity. |
| 32 | 2 | Producer Task identity. |
| 40 | 4 | Native ABI profile. |
| 44 / 46 | 2 each | Synchronization revision 2; atomic width 8. |
| 48 / 56 | 8 each | Data-file device/inode identity. |
| 256 | 8 | Native atomic incarnation counter. |

Other immutable header bytes are zero. The incarnation counter starts at zero and advances before an opened writer can expose an ID. It advances even if the previous owner accepted nothing: an issued but unaccepted ID must never be reissued after restart. Exhaustion rejects opening rather than wrapping.

The owner file persists one authoritative word, the incarnation. A separate atomic word in the producer control file publishes the retention floor. The existing native atomic qualification and control-publication fence apply to both.

## Append and accepted-ID retry

1. `next_publication_id()` issues an owner-local, nonwrapping sequence without writing the log or owner file. Gaps are permitted. New acceptances must use current-incarnation issued IDs in increasing order.
2. `append` resolves an already accepted ID first. Identical meaningful input returns its original reference, record ordinal and Queue sequence without another write, including when the log is full. Changed schema/format/flags, payload, Queue, schema reference or topology revision produces `Conflict`. A new attempt's sampled publication time does not replace an accepted record's time.
3. A new direct append checks identity, Queue membership, payload/header bounds and reserved count/byte capacity. It writes one complete immutable record with one Accepted destination. Record ordinals and Queue sequences continue across owner replacement. Input delivery timestamps, Queue context and prior publication identity do not become the new publication header; this layer constructs that header from the prepared message's schema, format, flags and payload plus the new ID/time.
4. A release-store of the record's end to the committed tail accepts it. All fallible preparation happens first. Reserved trivial index entries and Queue counters are installed without allocation afterward. The record remains immutable and the tail never decreases.

Issuance and append in the fixed file or a mapped extent avoid the Session administrative gate, filesystem lookups, file growth, new mappings and heap allocation. They still perform bounded validation, copy the payload, and may fault in file pages. Creating and mapping the next extent adds synchronous work to the boundary send. Queue lookup depends on the bounded outgoing Queue list, and accepted-ID lookup uses a bounded ordered index with logarithmic work in its record count.

Count or byte exhaustion returns `LogFull` before acceptance. A stopped/failed attempt before the tail store leaves an unaccepted suffix which a successor may overwrite. Neither recovery nor rejection truncates the file. A failure after acceptance but before returning a result is `OutcomeUnknown`; actor-owned `lookup(id)` or successor recovery resolves the accepted ID. An absent ID is settled only under this exclusive ownership, not by inspecting another live writer's possible in-flight request.

Recovery scans the retained committed range, checking complete record bounds, increasing initial publication IDs, consecutive record ordinals, admitted destination bindings and consecutive per-Queue sequences. A retry may refer to an earlier ID, and its retrying incarnation must follow the producer claim order. A malformed retained range fails closed without lowering the tail. A reader which encounters a malformed newly committed range becomes unusable until reopened. The failure tests exercise process termination on a running host.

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

When several reliable Source inputs share a producer-log reader, a cursor can use the Queue ID of an already indexed direct record to skip a record addressed to another Queue. Indexing validates each new record, and delivery uses a fully decoded record view. Each skip counts as one scan step within the Source's acquired cut. This relies on accepted records staying immutable in the open log. [Shared-log receive measurements](../benchmarks/results/shared-log-receive/X86.md)
