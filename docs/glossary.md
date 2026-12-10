# Angaria terminology

These definitions describe the terms used in Angaria's storage and recovery design. The [domain-object definitions](milestones/milestone-1.md#domain-objects) cover Registry, Task, Queue, both Queue Set kinds, Message, Publication, and Delivery. Introduce specialized terms with a definition or a link to their canonical definition.

## Independent messaging protocol

Framework **0.4.39** admits this protocol through the public API. The [public recorded runtime](public-runtime-admission.md) describes the supported profile and its limits; the [protocol design](independent-messaging-protocol.md) explains the synchronization. Ordinary established messaging does not acquire the Session administrative gate. Earlier Session-message-journal implementations are historical, rather than an alternate runtime.

| Term | Meaning in the current protocol |
| --- | --- |
| **Process token** | Private retained process identity initialized at binding and invalidated in a forked child by the existing coordination handler. Its hot probe needs no PID syscall or local lock; it does not supply a Task claim. See [ownership checks](performance-fork-aware-ownership.md). |
| **Two-plane mapped storage** | A recorded-delivery layout with two memory-mapped parts. The producer Task's log stores the accepted message records, including their payloads. Each reliable Queue has a bounded ring that stores references to those records for quick delivery. Reusing a ring slot leaves the message available for replay as long as its log record is retained. Allowed-loss Queues find messages directly in the log. [Recorded delivery](recorded-queue.md) · [Producer log](producer-log.md) |
| **Producer stream** | One Task-owned append log shared by its outbound Queues, with independent allocation/commit state. |
| **Committed tail** | The atomic end offset of that stream's accepted data. Publishing the tail accepts a message. The tail continues to advance if an older prefix has expired. |
| **Retained floor** | The first retained Queue sequence and publication ID in an eligible disk-limited producer log. A replacement Source begins replay at that sequence. A direct lookup or retry for an ID below the retained publication floor can return `HistoryUnavailable`. [Recorded history retention](public-runtime-admission.md#manual-reclamation) |
| **Replay cut** | A producer's fixed retained start, acquired committed boundary and record count, bound to its file identity. Iteration excludes later acceptances. A Session archive captures a vector of these per-producer cuts, which can represent different read times. [Public replay](public-runtime-admission.md#replay-export-and-inspection) |
| **Producer owner file** | Native per-producer incarnation storage bound to the log file's identity. Its counter advances before new IDs are exposed, including after an owner accepted nothing. It is separate from immutable message records. |
| **Publication capacity** | The configured maximum accepted publication-record count in the bounded stream. It bounds lookup storage, acknowledged destination receipt reservations and allowed-loss gap ledgers. |
| **Logical credit** | A monotonic per-Queue sequence marking returned transport capacity. It limits recover-from-log producer admission independently of descriptor publication and application acknowledgment. AllowLoss bypasses that admission limit while retaining recorded messages. |
| **Processing acknowledgment** | The application's explicit completion of an acknowledged Delivery. Consumer-owned progress commits it separately from message acceptance and transport credit. |
| **Recorded prefix reclamation** | An explicit producer operation that removes whole eligible extents below the retained floor, up to a cutoff covered by returned credit. The newest record stays retained. An open Source, archive or archive cursor pins the eligible producer against reclamation. [Recorded history retention](public-runtime-admission.md#manual-reclamation) |
| **Descriptor stamp** | An atomic Queue sequence published after a ring slot's reference words. It identifies a delivery hint; the producer log's committed tail remains acceptance authority. |
| **Connection generation** | A nonzero immutable identity for a fixed connection setup, checked at open and in matching descriptor hints. It is separate from producer/consumer Task incarnations. |
| **QueueCreditFull** | A private nonblocking send result: the new ID remains unaccepted because the Queue's logical credit is full. The caller may retry the same ID after consumption; no Error allocation or processing acknowledgment is required. |
| **Admitted connection** | An Active Queue and its Source whose ownership, policies, schemas, sealed catalog and native resources meet the implemented operational profile. Metadata activation alone does not admit every described policy combination. |
| **Sealed catalog / catalog seal** | The validated Registry/schema/topology snapshot and its persisted final Registry revision. The first valid endpoint opening or publication-ID issuance bootstraps resources and commits this seal. Later definition/topology mutation is rejected; replacing a Task changes its incarnation, not the catalog. Read-only capture requires an existing seal. |
| **Source operation image** | A reserved consumer-owned description of one operation's absolute Source, selected Queue, receipt or gap after-state. An atomic selector commits it; interrupted installation is replayed locally. |
| **Receipt ledger** | Reserved consumer-owned rows retaining each accepted destination's latest issuance and acknowledgment metadata in acknowledged mode. It is separate from the immutable message log and optional execution-event trace. See the [acknowledged progress file](recorded-acknowledged-progress.md#source-progress-file-30). |
| **Source operation generation / selector** | The nonwrapping counter identifying a consumer-owned progress operation, independent of Task incarnation and connection generation. Publishing the selector commits that operation; generation parity selects one of two fixed operation images. |
| **Applied generation** | The committed Source operation whose after-state has finished installation into the working, receipt and gap rows. A lagging value requires replay of the selected operation. It does not certify hint publication; attachment/settlement also reconciles credit and acknowledgment hints. |

## Session storage

| Term | Meaning in Angaria |
| --- | --- |
| **Superblock** | The fixed 4,096-byte session control area at byte offset zero of `session.ang`. It contains configuration and compatibility metadata, the section directory, mutable control fields, and the operation journal. The [superblock definition and layout](mapped-format.md#superblock) specify its contents. |
| **Fixed section** | A table or pool with capacity and location recorded when a session is created. Nonempty sections reserve storage after the superblock; zero-capacity sections allocate no bytes and have offset zero. Section contents can change even though their reserved sizes stay fixed. |
| **Section directory** | The thirteen descriptors inside the superblock that identify each fixed section's kind, entry stride, logical offset, entry count, and byte length. The descriptors locate the sections; they do not contain the section data. |
| **Canonical layout** | The section order, sizes, and offsets prescribed by the format version and recorded capacities. The decoder requires this layout, rather than accepting arbitrary nonoverlapping section arrangements. |
| **Stride** | The byte width of one entry in a section. A section's byte length is its entry count multiplied by its stride. |
| **Fixed reservation** | The superblock, all fixed sections, and their alignment padding. Its size depends on the configured capacities, and the arena begins after it. |
| **Superblock prefix** | The first 4,096 bytes of the session file. Step 2.1's encoder produces this prefix provisionally, before file allocation, bootstrap, or session publication. For the reserved region that includes the fixed sections too, use **fixed reservation**. |
| **Arena** | Administrative storage for variable-sized allocations beyond the Session's fixed reservation, including definitions, transaction manifests and topology reservations. Current message records, connection descriptors and processing receipts live in separate producer/connection/progress files. |
| **Committed prefix** | A sequence of committed records ending at its owning stream's authoritative tail. The administrative Session arena and each producer log have separate tails and recovery rules; a Session scan does not establish message acceptance. |
| **Logical offset** | An unsigned 64-bit byte address within a storage layout. Session metadata and fixed producer logs use file offsets. A segmented producer log translates its logical offset into a segment and an offset in that file. Zero denotes a null reference. |
| **Root** | A top-level stored reference or control value identifying current state, such as the latest manifest reference, Registry revision, or allocation tail. A root is not necessarily a pointer or offset. |
| **Extent** | A contiguous file allocation representing one logical address interval. Each producer segment occupies one extent and has its own immutable header. |
| **Producer segment size** | The `producer_log_segment_bytes` value for a Task. It defines the spacing of segment addresses and includes each segment's header. In bounded mode the configured producer byte budget can limit the last segment's size. [Task storage configuration](configuration.md#tasks) |
| **Administrative segment allocation quantum** | The `session.segment_bytes` unit reserved for a future administrative storage layout. |

## Encoding and native resources

| Term | Meaning in Angaria |
| --- | --- |
| **Codec** | Code that encodes process-local values into specified bytes and decodes those bytes into values. The superblock codec also validates immutable metadata and section geometry. It does not serialize native C++ object layouts. |
| **Required capability** | A bit in an immutable header's required-feature mask. Live binaries must understand the required format, capabilities and synchronization revision before mutable access. Current public Sessions use format **5.13**, required-feature mask **0xff** and synchronization revision **2**. |
| **Message record** | A portable 80-byte header plus application payload, defined by the [message-record contract](message-record.md). It carries a complete publication identity and exact schema context without native offsets or destination receipt state. Encoding it does not admit a publication. |
| **Message / MessageView / Delivery** | Message owns its header, payload bytes, and bound decoding context. MessageView owns the same MessageHeader value and borrows bytes. Delivery combines a MessageView with its active acknowledgment/release token. Copying a message preserves its entire header but does not retain the delivery obligation; see the [API contract](api.md#messages-and-receive-events). |
| **Log archive** | An owning public view of accepted publications within captured per-producer cuts and their exact schema catalog. Cursors keep those cuts and their reader claims alive after the archive handle is dropped. An owning copy of a message is independent of those claims. |
| **Capture** | An ordinary binary stream of consecutive canonical message records, with no additional header or embedded definitions. A Log archive can export this flat format; retain the matching catalog for schema-aware inspection. [Capture helpers](capture-inspection.md) bound and validate framing; their I/O does not establish Queue admission, delivery, or durability. |
| **Inspection catalog** | An owning copy of a source Session's Field and message-schema definitions used by the [generic inspector](capture-inspection.md#retain-the-source-catalog). It retains exact versions independently of native handles and requires the separately retained source Session identity. |
| **Text interning** | Store each distinct UTF-8 byte sequence once and assign a Session-local ordinal to it. A Symbol is limited to 64 Unicode scalar values. Both text pools keep committed entries for the life of the Session. [Text pool contract](text-pools.md) |
| **Opaque payload** | Bytes preserved without interpreting their contents. A message record can frame a known payload format without implementing its serializer or validating that format's application syntax. |
| **Bounded byte payload** | An opaque payload with a maximum byte count in its exact schema. A message carries its actual count, which can be zero. [Bounded-byte contract](bounded-byte-payloads.md) |
| **Payload format label** | The declared representation of a message's bytes. A bounded schema can identify generic opaque bytes, FIX TagValue, or SBE. [Labeled payload contract](labeled-payloads.md) |
| **Little-endian** | Integer encoding in which the least significant byte is stored first, at the lowest byte offset. |
| **Logical representation** | A Field's meaning and value constraints beyond its storage bytes. For example, a Boolean permits only zero and one. [Basic logical Fields](logical-fields.md) · [Extended scalars](scalar-formats.md) |
| **Scalar** | One value at one position in a schema, such as an integer, date, or duration. |
| **UTC offset** | The local clock's difference from UTC in seconds. A positive offset means the local clock is ahead of UTC. |
| **Fixed array** | A fixed number of values with one shared element Field definition. [Compound Fields](compound-fields.md) |
| **Tuple** | A fixed sequence of Field values. The member definitions may differ. [Compound Fields](compound-fields.md) |
| **Repeating group** | A fixed Binary Field containing an active row count and space for a fixed maximum number of rows. Each active row follows the same tuple definition. [Compound Fields](compound-fields.md) |
| **GUID** | Globally unique identifier. Angaria preserves all 16 octets and prints their standard hexadecimal grouping. [Extended scalars](scalar-formats.md#binary-representations) |
| **Storage base** | The underlying integer or character representation and fixed byte width used by a Field. Logical metadata can constrain it without changing an existing base code's meaning. |
| **Closed enumeration** | A named mapping of distinct numeric values to distinct labels; numbers outside the mapping are invalid. Changing the mapping requires a new immutable Field identity. |
| **Fixed ASCII** | An exact number of bytes in `00..7f`, including any explicitly supplied control or padding bytes. It is distinct from variable-length UTF-8 text. |
| **ABI profile** | An Application Binary Interface profile identifying the native OS/CPU and shared-memory access requirements for live attachment. Portable metadata decoding can inspect a foreign profile; using it live requires a qualified compatible native adapter. |
| **RAII** | Resource Acquisition Is Initialization: C++ ownership in which an object's lifetime controls a resource, and its destructor releases that resource. File and mapping owners use this to manage native handles. |
| **File descriptor** | A process-local integer handle used by native calls to refer to an open file. A borrowed descriptor does not transfer ownership to the caller. |
| **Notification generation** | In the [endpoint wait contract](endpoint-waits.md#linux-notification-resources), an identifier for one live wake registration. It advances when the owner reopens the resource, even under the same Task claim. |
| **Device/inode identity** | The native device and inode numbers identifying an underlying file. Different pathnames or hard links can identify the same file and must share its process-local mapping bookkeeping. |
| **Alias** | Another handle or pathname referring to the same underlying device/inode identity. Aliases share mapping bookkeeping, while access permissions and byte limits remain per handle. |
| **Hard link** | An additional pathname for the same underlying file. A symbolic link instead names another path; the native file API rejects symbolic links in the final pathname component. |
| **Mapped region** | An owned virtual-memory mapping of a file range. It retains the backing file state; its exposed byte spans borrow the region's lifetime. |
| **View** | A borrowed byte span referring to retained storage. Its validity depends on the borrow that produced it. In acknowledgment-free receive, the next admitted receive ends the preceding MessageView borrow, including one that times out. An owning Message copy survives that boundary. |
| **Page** | The host operating system's unit of virtual-memory mapping. Its byte size is queried at runtime and need not equal the superblock's 4,096 bytes. |
| **Shared mapping** | A file mapping whose updates are visible through other mappings of the same file. Visibility alone does not provide atomic updates, thread synchronization, or power-loss durability. |
| **Atomic word** | A naturally aligned eight-byte value accessed indivisibly through the qualified native adapter. All accesses to such a live word use atomic accessors; publication ordering and storage durability are separate properties. |
| **Ordering fence** | A compiler/hardware barrier ordering memory operations around a synchronization boundary. It does not flush file contents for power-loss durability. |
| **Open file description** | The kernel state behind an opened file descriptor. Duplicated or fork-inherited descriptors share that state and its `flock` lock; separate opens have independent descriptions. |
| **Mapping lease** | Process-local bookkeeping protecting a live mapping's exposed range against resize through another handle for the same underlying file. It does not protect against external truncation. |
| **Positional I/O** | Reading or writing at an explicit file byte offset without advancing a shared file-position cursor. |
| **Fork** | The operating-system operation that creates a child process with inherited process state. Inherited Angaria owners do not become child-owned resources. |
| **Exec** | The operating-system operation that replaces the program running in a process. It removes inherited memory mappings and closes descriptors marked close-on-exec. |

`SuperblockBytes` represents the complete serialized 4,096-byte control area. `SuperblockConfiguration` contains only the process-local immutable configuration values returned by the metadata decoder. It excludes mutable roots and journal state. Successful metadata decoding does not establish a recovered, usable Session.

The [native storage contract](native-storage.md) defines file/mapping ownership, range checks, leases, and their process boundaries.

## Ownership and recovery

| Term | Meaning in Angaria |
| --- | --- |
| **Task claim** | An exclusive attachment to a logical Task, retained by its Task handle and dependent endpoints or actor-bound Registry views. OS ownership and a recorded incarnation distinguish a live owner from an earlier attachment. |
| **Registry snapshot** | An owning copy of every entity definition at one committed Registry revision, captured under one mutation gate. It includes topology states and relationships, but not historical Task attachment diagnostics. |
| **Historical cut** | The final Registry definitions visible at a chosen committed revision. All changes within that revision's atomic batch appear together; later registrations and revisions are absent. |
| **Bootstrap** | Initializing a new session's storage, creator Task, metadata, and starting state before making the session available for use. |
| **Incarnation** | The generation of a Task attachment. Reattachment advances it so identities and tokens from an older claim remain distinguishable. |
| **Session bootstrap** | Creation of the initial Session definition, creator Task registration, and creator claim before the initialized session directory becomes visible at the requested path. The Session flags word records completion. |
| **Staging directory** | An exclusively created temporary sibling of the requested session directory. Creation initializes it completely, then atomically renames it to the requested path without replacing an existing target. An unpublished directory left by a killed creator is not an attached Session. |
| **Mutation gate / administrative gate** | The process-local mutex and interprocess file lock serializing Registry setup, Task attachment bookkeeping, administrative recovery and admission. Established ID issuance, send/status, receive and processing progress do not acquire it. Producer and Source ownership instead protect their own state. |
| **Mutation guard** | A move-only, thread-affine owner of one mutation-gate acquisition. It retains its controller and releases the file lock before the local mutex when destroyed. |
| **Thread-affine** | Requiring acquisition, use, moves, and destruction on the same thread. This applies to mutation guards because they own a thread's mutex lock. |
| **Session controller** | Process-local shared ownership of a session file, coordination resources, mutation mutex, and Task claim bookkeeping. Opening this private resource layer does not establish recovered public Session state. |
| **Task lease** | The internal shared lifetime owner of a Task's native claim lock and optional parent lease. A lease alone does not establish a persisted Task incarnation. |
| **Provisional Task claim file** | A stable coordination file created for an unused Task ID after registration preflight but before its journal intent. An aborted attempt may leave it for a later registration to reuse. Its existence neither registers nor attaches a Task, and it is never unlinked or replaced by Angaria. |
| **Schema family** | The immutable schema versions sharing one logical message type and name. Each exact type/version pair remains a distinct identity, and a new version preserves earlier definitions and ordered Field lists. |
| **Draft entity** | A registered Queue or Queue Set whose definition can still be completed before activation. It has no sending/receiving endpoint or allocated ring. Nonzero ownership and membership references must already resolve. |
| **Activation** | The one-way metadata transition from Draft to Active after ownership, membership, policy and administrative resource checks. Operational admission subsequently validates the supported complete graph and creates its producer, transport and optional progress files before sealing. |
| **Endpoint handle** | A move-only public `QueueWriter`, `SourceQueueSet` or `PublishingQueueSet` retaining its logical Task claim and admitted resources. |
| **Fan-out** | Accepting one publication for several Queues owned by the same producer. All-destination policy accepts all configured routes together. Partial policy accepts the eligible routes when some Queues are full and retains the outcome for every Queue in the set. |
| **Topology revision** | The version of a fixed routing definition, separate from a Task incarnation or connection generation. An admitted Queue connection uses its Queue activation's Registry revision; its producer log binds the whole sealed catalog revision. Publishing metadata has its own destination-snapshot counter. |
| **Operation journal** | The reusable 2,048-byte administrative area inside the Session superblock describing an administrative operation's intent, commit state, and inline recovery commands or append-manifest reference. It does not commit current message acceptance or acknowledgments. |
| **Operation generation** | The journal counter distinguishing accepted operations, including fixed-state updates that do not append records. A plan proposes the last completed generation plus one; an unaccepted rolled-back intent does not advance the stored counter. |
| **Journal recovery** | Finishing a committed administrative operation or rolling back an unaccepted Prepared operation. It is separate from producer-log recovery, consumer-owned progress repair and application message replay. See the [failure qualification](native-qualification.md). |
| **Manifest** | An append-transaction record identifying the operation's new records and redo commands. It lives in the arena, separately from the reusable journal. |
| **Append batch** | One contiguous group of new arena records followed by its manifest. The initial allocator rounds each record to 64 bytes, and one journal commit establishes acceptance for the whole batch. |
| **Append allocation plan** | Size-only accounting for every record, immutable/mutable boundary, envelope, manifest reference, redo frame, and padding in an append batch. It checks the complete byte ceiling before payload images are constructed; it does not reserve space or commit acceptance. |
| **Transaction plan** | A process-local proposal containing new records, absolute redo commands, and the snapshot on which they were based. The native journal rejects a stale snapshot before writing a new intent. |
| **Redo** | Reapplying a committed operation's absolute after-values so interrupted work completes without repeating its logical effect. The administrative journal and consumer progress images have distinct owners and commit points. |
| **Redo target allowlist** | The byte-level rules permitting changes only to declared mutable words. It excludes immutable metadata/payload, reserved bytes, the journal, and final roots owned by the journal engine; it does not validate application or Registry semantics. |
| **Fault checkpoint** | A private test boundary after an actual store or file operation where a worker can pause for termination or simulate an I/O failure. It is not an application callback. |
| **Commit point** | The authoritative publication of an operation: the producer committed tail for acceptance, the consumer selector for processing progress, or the administrative journal's Committed state for administrative changes. Recovery may finish derived effects afterward. None alone promises power-loss durability. |
| **Delivery pin** | The Source's outstanding acknowledged Delivery, represented in consumer progress by its exact issuance/token. Repeated receive retains it; acknowledgment completes it, while release or close permits redelivery. Retained log bytes remain available independently of ring reuse. |
| **Acknowledged prefix** | The contiguous leading Queue sequence whose deliveries have committed processing acknowledgments. The producer-visible atomic hint is a conservative committed lower bound and can lag until consumer recovery reconciles it. |
| **Reserved progress** | Consumer-owned processing state, two operation images and receipt rows allocated before messaging. Receive, acknowledgment, release and replacement repair need no message append or Session journal space, including when the producer log is full. See [acknowledged progress](recorded-acknowledged-progress.md). |

Historical Session-gated documents also use **terminal receipt**, **Delivery gap** and **DeferredClose** for their former allowed-loss and cleanup engine. That engine has been retired. The current [allowed-loss protocol](source-selection-contract.md#allowed-loss-admission-and-delivery) uses producer-owned immutable recording and consumer-owned gap progress; it does not reuse the former engine.

The [concurrency and recovery contract](concurrency.md) specifies these protocols. The [mapped format](mapped-format.md) specifies their byte representations.

## Multi-input Source terms

The [Source contract](source-selection-contract.md) defines these terms. Strict and RoundRobin arrived in step 5.2, Fair in 5.4, WeightedRandom in 5.5, and configured allowed loss in 5.6.

| Term | Meaning and status |
| --- | --- |
| **Source coordinator** | One consumer owner/mutex, Source-wide acknowledged pin and scheduler, with independent per-input progress; it does not combine independently issuing consumer pins. |
| **Readiness cut / unknown readiness** | Finite acquired tail per distinct producer used for one decision. A bounded scan that has not reached it is unknown, not proof that a Queue is empty. |
| **Plain RoundRobin / last-selected member cursor** | Equal message turns across ready inputs in stable Queue-ID order, ignoring priority. One Source-wide cursor records the input actually issued; it advances only on fresh issuance. Implemented in step 5.2. |
| **Priority-group cursor** | Last selected member within one numeric priority level. Separate cursors preserve round-robin ties across higher-priority preemption. |
| **Fair round / lazy budget epoch** | Per-input message allowance equals priority; higher eligible priorities run first. Source round and tagged input allowances permit replenishment without rewriting every input. |
| **Effective seed / random state** | The stored starting value for WeightedRandom's deterministic generator and its current position in the sequence. Required acknowledgment saves the current state with each issued message. None restarts from the effective seed on reopen. |
| **Protected pending head / resume anchor** | A previously issued or explicitly anchored immutable Queue message that loss may not skip, separate from the Source's one active processing pin. |
| **Resolved-through / certified acknowledged-through** | Distinct delivery-resolution and processed-prefix positions. A gap advances resolution and never certifies that skipped messages were processed. |
| **Pending gap notification** | A committed gap reference that can repeat after interruption until subsequent successful receive-result settlement; it is not a processing token. |
| **Freshness window** | For AllowLoss, the newest K accepted Queue sequences at a fixed producer cut. K is configured ring capacity; protected messages remain eligible even when older. This is a sequence window, not an application-timestamp filter. |
| **Loss restart floor** | The lowest sequence replayed by a replacement loss-enabled None consumer after a committed gap. It never moves backward when a marker or anchor clears. |
| **Reserved generation debt** | Bounded progress generations kept available for committed anchors, pending None notifications and an active pin's terminal resolution. Unrelated fresh operations cannot consume those obligations. |
