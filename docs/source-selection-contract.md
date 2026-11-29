# Multi-input Source Queue Set contract

Step **5.1**, framework **0.5.1**, reviewed this consumer-owned selection/progress contract. Step **5.2**, framework **0.5.2**, implements multi-input Strict and plain RoundRobin, one Source owner/global pin, separate input progress and bounded finite-cut scans. The [current profile](public-runtime-admission.md#implemented-profile) uses native format 4.0, Source progress 2.0, recover-from-log and Spin in both acknowledgment modes. Fair (5.4), WeightedRandom (5.5) and AllowLoss (5.6) remain future behavior. Unsupported combinations reject before mutation.


The [Wiki](https://github.com/smangano/angaria/wiki/Angaria) defines strict priority with round-robin ties, fair selection that serves higher priorities until their budgets are spent, and random selection proportional to priority. The rules below make those policies precise. Fair is not cyclic weighted service across all priority levels. The requested plain RoundRobin policy adds equal-turn selection across all inputs, independently of priority.

## Ownership, order and public results

A **Source coordinator** is the single consumer owner of a Source's input connections, scheduling state and processing obligation. It replaces the current single-input wrapper; it is not a collection of independently issuing `RecordedAcknowledgedConsumer` objects. Several such objects would create several outstanding pins, contrary to the public Source contract.

- Every Queue still has one producer Task and one Source. Membership, priorities, effective seed, schemas and delivery/acknowledgment policies are frozen before runtime admission. Online changes remain unsupported.
- One Source operation mutex and native owner protect that Source. Sources with disjoint owners do not share a messaging lock, counter, progress journal or mutable reader. The Session administrative gate remains outside normal messaging.
- Every input has its own next-delivery position, forward scan cursor, candidate and processing state, even when several inputs use one producer log. Within one Source, reuse a reader/mapping and validated producer metadata for each distinct producer; never reuse one input's cursor as another's position.
- Preserve FIFO order within each Queue. There is no cross-Queue publication or receive order, including between Queues sharing a producer log. A priority decision may choose a later publication from another Queue.
- Required acknowledgment has exactly **one Source-wide active pin**. Its `DeliveryToken` includes Queue identity. Repeating receive returns that same token, header and dequeue time before probing other inputs. Acknowledge/release never affect another input.
- A released input head remains **protected pending**: it can be reissued, but not skipped by future loss policy. Several inputs can have protected pending heads while only one Source-wide delivery is active.
- Acknowledgment-free delivery returns `MessageView`; its borrow ends at the next Source receive attempt, including timeout/error, or close. An owning copy preserves the exact observed `MessageHeader`, payload and decoding context. The existing unchanged-failure/uncertainty rules for acknowledged borrows remain in force.

The public `receive`, `acknowledge`, `release`, `close`, `Delivery`, `MessageView` and `DeliveryGap` shapes suffice. Step 5.2 changes no public receive signature or status query. In particular, policy names in TOML or proposed inspection types do not imply runtime support.

## Finite readiness decisions

An input is **ready** when its next eligible Queue message or gap is known at the current selection decision. **Empty at a cut** means validated scanning has reached that producer boundary without such a candidate. **Unknown** means bounded scanning has not resolved readiness, or recovery/validation is required; it does not mean empty.

Start a decision by acquiring one finite committed-tail boundary, or **cut**, per distinct producer. Inputs sharing a log use the same cut. These sequential acquisitions form a vector of producer boundaries, not a global atomic instant. Publications after a producer's cut enter a later decision. Payload/candidate preparation must still validate accepted immutable records and destinations within those cuts.

Each probe examines at most **32 producer records in total across the Source**, plus O(N) fixed input/policy checks, where N is frozen input count. Share scan opportunities among unresolved inputs in canonical order rather than letting one unresolved input monopolize every probe. Retain cuts, per-input cursors and oldest unselected candidates across scan-budget yields and nonblocking timeouts. Otherwise a continuously growing unrelated stream could move the horizon forever. Do not use a full-prefix `capture()` on every selection, restart scans from record zero on every poll, or decode every application's payload merely to establish readiness.

RoundRobin may decide once cyclic contenders before the first ready input are known empty; an earlier unknown contender must be resolved before it can be bypassed. Inputs later in that search cannot change the choice. Strict may decide once the highest relevant priority group and its ties are resolved; unresolved lower groups cannot change that choice. Fair and WeightedRandom resolve the complete ready set before selecting. An unknown higher contender cannot be omitted to serve a lower Queue, nor may random weights be calculated from only easy-to-discover heads. A corrupt input returns the appropriate error; it is not silently removed from the ready set.

A scan yield may return `ReceiveTimeout` for a zero-timeout call without issuing anything. A positive-timeout receive continues bounded probes until a result/error/deadline. Once the relevant set is genuinely empty, finish that decision and acquire fresh cuts on the next probe. Tentative cuts/candidates are derived local state, not processing commitments. Replacement can rebuild them from authoritative progress. A deadline is checked between bounded probes; Spin and operating-system scheduling provide no hard real-time bound.

## Selection policies

Canonical membership order is ascending numeric `QueueId`. Larger numeric priority has higher rank for Strict/Fair and supplies weight for WeightedRandom. Plain RoundRobin ignores priority. RoundRobin and Strict accept stored priority values 0–255; Fair and WeightedRandom accept 1–255. Defaults remain Strict. Step 5.2 adds the distinct `SelectionPolicy::RoundRobin` name and `round_robin` TOML value with appended wire code 4, preserving Strict/Fair/WeightedRandom codes 1/2/3. It is not an alias for equal-priority Strict.

### Plain RoundRobin

Use one Source-wide **last-selected member cursor**, initially before the lowest Queue ID. Search cyclically immediately after that member, skip inputs proven empty at their cuts, and issue one message from the first ready input. Set the cursor to the input actually selected, not merely the next ordinal after its old value. If an earlier cyclic input remains Unknown, continue its bounded readiness work before bypassing it. An all-empty decision leaves the cursor unchanged.

With always-ready A, B and C in Queue-ID order, service is `A, B, C, A, B, C` regardless of their priorities. If A was selected and B is empty, C can be next; the following search starts after C. An input that becomes ready again rejoins at its normal cyclic position, without accumulating missed turns. Queue priorities remain recorded metadata, with no effect on this policy. RoundRobin uses neither budgets nor random state; `random_seed` is invalid for it.

Advance the cursor once per fresh committed acknowledged issuance, or completed local unacknowledged issuance, including reissue after release. Pinned repetition, acknowledgment, release, gaps, empty probes and precommit failures do not advance it. A postcommit uncertain return retains its committed advance. Required mode preserves the cursor through close/replacement; None resets it before the lowest member on reopen. Keep the specialized direct one-input path.

With N fixed inputs, continuing receive progress and resolved readiness, a continuously ready input waits for at most N−1 other fresh message issuances between its turns. Equal turns concern messages, not bytes or processing time. This is not a wall-clock guarantee; an application can hold a pin, and scan yields/gap notifications are not message turns.

### Strict priority and ties

Choose a ready input from the highest ready priority group. Within that group, search cyclically after its last selected member; initial search starts at its lowest Queue ID. Advance only that group's cursor when a fresh message issuance commits (or the unacknowledged local issuance completes). Empty members remain in the stable membership order; probing/skipping one does not itself move the cursor.

Keep a separate cursor for every present priority group, at most `min(N, 256)` rows. A single global cursor is incorrect for Strict: with A(id 1, priority 7), H(id 2, priority 8) and B(id 3, priority 7), repeatedly ready H could reset a global cursor so B always wins over A. Separate cursors produce `A, H, B, H, A` when H alternates between empty and ready. Acknowledged close/replacement preserves these cursors; unacknowledged reopen follows the reset rule below.

Continuously ready higher priorities may starve lower ones. Strict promises no lower-priority service share or waiting bound.

### Fair: ranked message budgets

Each input receives its priority number of **message issuances per round**. Choose the highest-priority ready input that still has allowance, with the same per-priority round-robin ties as Strict. One issuance spends one credit, independent of message bytes, application processing time or acknowledgment delay. With continuously ready A:2, B:1 and C:1, initial service is `A, A, B, C`, not `A, B, C, A`.

If some input is ready but no ready input has allowance, increment the Source round once and select with fresh allowances. Idle inputs cannot hold a round open. If all inputs are empty, advance nothing. An input retains unused allowance within its current round; after the round changes, old allowance is discarded and never accumulated. Preserve tie cursors across rounds and higher-priority service.

Initialize Fair at round 1, with zero/older-tagged input rows interpreted as fresh configured allowance and group cursors before their lowest member. Use **lazy replenishment**: Source stores a round, and each input stores `(budget_round, remaining)`. A row from an older round has effective allowance equal to its configured priority. A committed issuance normalizes/debits only the selected row. Advancing a round does not rewrite all N rows or create an N-row operation image.

When all inputs stay ready, each completed round serves their configured message quotas. With continuing receive calls, finite membership and resolved readiness, positive quotas prevent lower priorities from being indefinitely bypassed by replenishment. This is not byte fairness, CPU fairness or a wall-clock bound; an application can hold the one acknowledged pin arbitrarily long. Source-round exhaustion rejects a fresh issuance before mutation; protocol counters never wrap.

### WeightedRandom

At a resolved ready set R, input i has weight `priority(i)` and probability `weight(i) / sum(weight(R))`. Build cumulative intervals in canonical Queue-ID order. Empty inputs have no interval. A singleton ready set needs no random draw; the one-input specialization uses direct delivery. Check the total configured weight at admission; every ready subset then fits the chosen unsigned arithmetic.

Use a specified **SplitMix64** state transition rather than a standard-library distribution whose exact sequence can vary by implementation. All following arithmetic is unsigned modulo 2^64; this intended generator wrap is distinct from nonwrapping protocol generations:

```text
state = state + 0x9e3779b97f4a7c15
z = (state XOR (state >> 30)) * 0xbf58476d1ce4e5b9
z = (z XOR (z >> 27)) * 0x94d049bb133111eb
output = z XOR (z >> 31)
```

For ready weight sum W, compute `threshold = 2^64 mod W` using overflow-safe unsigned arithmetic. Reject outputs below threshold; otherwise use `output mod W` as the cumulative-interval bucket. Keep the ready set and its weights fixed throughout a rejection loop. Include rejected draws in the proposed after-state, and commit that state only with the actual issuance. Unbiased rejection has expected constant cost, not a fixed worst-case draw count. Do not cap and restart the same rejected block indefinitely; step 5.5 measures draw/rejection cost without promising a hard latency bound.

The [primary SplitMix64 reference](https://prng.di.unimi.it/splitmix.c) supplies the constants. Seed-zero golden outputs begin `e220a8397b1dcdaf`, `6e789e6aa1b965f4`, `06c45d188009454f`, `f88bb8a8724c81ec`.

Programmatic seeds allow the full `uint64_t` range, including zero. Explicit TOML seeds allow 0 through `INT64_MAX`, matching TOML integer limits. An omitted seed is generated once before the Source creation commits and its effective value is recorded. An exact registration retry with an omitted seed reuses that value. Reattachment never obtains new entropy for an existing Source. `random_seed` remains an error for other policies.

WeightedRandom has no deterministic starvation bound. A seed reproduces choices only with the same readiness sets, ordering and operation history; it does not reconstruct independent producers' timing or consumer execution order. Optional execution traces remain later tooling.

## When scheduling advances

| Operation/result | Scheduler effect |
| --- | --- |
| Fresh acknowledged issuance, including reissue after release | Commit exactly one RoundRobin cursor advance, strict tie rotation, fair charge/possible replenishment or random after-state with the global pin and selected input/receipt. |
| Successful unacknowledged message return | Advance local scheduler once; do not introduce a durable image for every ordinary message. |
| Repeated pinned receive | Return the existing delivery; no selection, draw, budget charge or new issuance. |
| Acknowledge or release | Resolve that token; no extra scheduling charge or RoundRobin cursor advance. Released head remains eligible/protected; next receive selects normally among inputs. |
| Empty probe, scan-budget yield, timeout, validation/preparation failure before commit | No scheduling mutation; safe derived scan work can be retained. |
| Commit followed by interrupted installation/uncertain return | Retain the committed after-state. Settle that Source before another selection; never redraw or debit again for the committed issuance. |
| Gap notification | No message quota, RoundRobin/tie rotation or committed random draw. Its protected resume message spends those when issued. |

Required acknowledgment persists scheduling with processing progress. Close/reopen or owner replacement preserves committed policy state while releasing an old active pin to protected Pending. This prevents a restart from repeatedly granting fresh fair budgets or draws.

With acknowledgment `none`, scheduling is local and resets on reopen: initial RoundRobin/group cursors, initial fair round/allowances and the recorded effective random seed. Default recover-from-log replay still starts from the beginning and may redeliver messages. The seed is reused, not regenerated. Do not add per-message persistence to this mode merely to preserve a consumer execution schedule that its contract does not promise.

## Source storage and commit protocol

### Planned layout and reservations

Step 5.2 changes the native Session format to **4.0**, retaining atomic synchronization revision **2**. Add required feature **0x8**, Source-coordinated progress, to the current mask 0x7, yielding **0xf**. Use connection subformat **4.0** and Source progress subformat **2.0** for shared Source binding; producer-log **header 3.0** and Publication kind/encoding **1/1** stay unchanged. The current connection encoder shares the producer-log version constants; step 5.2 separates those constants so unchanged format-3 producer records are not relabeled as a new codec. Earlier native/binding/progress versions reject before recovery or mutable access. Replace the old scalar progress reader; introduce no old-format runtime or migration adapter. These are the current step-5.2 versions. Step 5.1 used format 3.0; its Sessions must be recreated.

One reserved **Source progress file** binds the Source identity, owner Task, acknowledgment mode, canonical memberships/priorities, effective seed, each connection's generation/inode, producer identities/capacities and its own inode. Every input connection binds the same Source progress identity. Reserve the small Source control file in both modes; acknowledgment `none` uses no ordinary per-message progress image or receipt ledger. Its durable portion supports ownership and later loss settlement, while its scheduler stays local.

The implemented bounded blocks and reserved future fields are:

| Block | Reservation and purpose |
| --- | --- |
| Header/control area | First 4 KiB, including immutable Source geometry/context and separate cache-line control words for selected/applied generations. |
| Membership table | 128 bytes per input; immutable bindings, capacity, priority/group, delivery mode and extent references. |
| Source scalar state | 128 bytes: owner/issuance, one global pin, RoundRobin cursor, fair round/PRNG state where authoritative, and pending gap-notification identity. |
| Input working rows | 128 bytes per input: resolution, certified prefix, credit where authoritative, protected head/reference, fair epoch/allowance, loss fence and gap ledger position. |
| Priority-group rows | 16 bytes per present Strict/Fair priority group, holding its last selected member; group membership is immutable. RoundRobin and WeightedRandom need no group rows. |
| Two operation images | 512 bytes each; absolute Source state, one input row, one group row, at most one receipt and one gap entry, plus bounded context/target tags. Unused targets/fields are canonical zero. |
| Processing receipts | Required mode only: 64 bytes per possible Queue sequence, with total bound `64 * sum(P_i)`, where P_i is that input producer's publication-capacity reservation. |
| Gap ledgers | AllowLoss inputs only, once admitted in 5.6: 64 bytes per possible gap, conservatively bounded by P_i entries. Records preserve inclusive range, observed accepted boundary, anchor and captured operation/time context. Recover-from-log inputs reserve no gap ledger. |

Thus reserve checked `align(4096 + 128N + 128 + 128N + 16G + 2*512)` control/table/image bytes, plus separately aligned receipt/gap extents as applicable. The [progress-2.0 format](recorded-acknowledged-progress.md#source-progress-file-20) fixes actual offsets, alignment, zero rules and independent codec tests before mutable use. Loss-capable row fields and extent descriptors are reserved then; no loss policy is enabled early. Step 5.6 adds required feature 0x10 for admitted loss bindings, requiring reader support before interpreting those resources.

N is bounded by configured memberships per set and available Queue IDs; G is at most `min(N,256)`. Validate sums/products/alignment, aggregate file bytes, publication/receipt/gap counts and mapping/address-space requirements before sealing. Several inputs sharing a producer still need independent receipt/progress capacities; state the reservation rather than assuming a shared issuer gives each input an independent P_i supply. Preopen/map resources and allocate local tables/candidate buffers once. No per-message path checks, growth or mappings are introduced. Logs remain finite; neither progress nor loss reclaims them.

### Authoritative state and recovery

For required acknowledgment, the Source/input rows are authoritative for processing and returned credit. Peer-visible connection credit/acknowledgment/incarnation words are derived hints. In acknowledgment-free mode, existing atomic connection credit remains authoritative only for monotonic transport admission; it is not a durable delivery or processing cursor. Source loss rows, when used, are separately authoritative for committed gaps/restart floors. Recovery must never reset previously returned credit to an older Source row or interpret it as certified processing.

Under the Source mutex/actual owner claims:

1. Settle any previously selected operation and repair required hints before making a fresh decision. Prepare and validate the return view/token and complete after-state in local preallocated storage. Check all counters, targets and terminal-resolution capacity before mutation.
2. Write the inactive 512-byte absolute image. Publish its generation with the existing `AtomicWord::publish_control` ordering; **selector publication is the commit point**. Preserve its stronger reuse barrier, not merely release/acquire on image reuse.
3. Install the selected input, optional receipt/gap/group and Source after-values. RoundRobin updates its cursor in Source scalar state and requires no additional group-row write. Publish applied generation. Finish installation before reusing either image slot for another operation.
4. Reconcile the affected connection's monotonic hints and return. An applied generation certifies installation, not hint publication. An interrupted committed operation returns uncertainty and is settled from its selected image; an inactive complete-looking image is never promoted.

Normal operations write only the selected input and at most one group/receipt/gap row, independent of N and retained ledger size. Lazy fair epochs keep reset inside this bound. Gap ranges do not rewrite every skipped receipt; their committed ledger entry and input resolution establish Lost state for that range. Individually issued/acknowledged receipts cannot be covered by such a range.

Opening acquires the actual Source progress claim, validates the complete immutable Source/membership context and acquires all actual connection claims in canonical Queue-ID order before publishing a new Source owner/incarnation. Partial claim acquisition unwinds locally without Source mutation. Hold the Source progress inode claim as the common authority. After selected-image settlement, reconcile **all inputs**, even if applied equals selected and an input was absent from the last image. Release a predecessor's active pin to that input's protected Pending state; preserve other protected heads. Rebuild affected input cursors/derived candidates once before returning a usable handle. Cold work may scan affected retained streams; normal delivery cannot repeat that prefix scan.

Invalid authoritative Source state fails the whole affected Source closed; it cannot be made usable by silently dropping an input. A partial-open ownership conflict returns `OwnershipBusy` without publication. Unrelated established Sources/connections remain independent. Process/Thread/parent claims and rejection before inherited local locks remain unchanged. Interruption on a coherent running host is supported; no synchronous flush or power-loss guarantee is added.

Existing tokens retain exact Source, Queue, sequence, consumer incarnation and issuance checks. Reserve a fresh issuance's own generation and one terminal resolution, as today. Existing pins remain repeatable/resolvable when fresh issuance is exhausted. No generation, issuance, Queue sequence or fair round wraps; further fresh operations can reject at exhaustion.

A gap also reserves its follow-up work before commitment: required mode needs its gap generation plus anchor issuance and one terminal resolution; None needs its gap and necessary marker/anchor settlement image. Maintain bounded Source reservation debt for every outstanding gap anchor and active terminal obligation, updated with the selected input rather than rescanning all rows per message. Other fresh operations cannot consume this debt; consuming/settling the corresponding obligation releases it. Repair of an already selected image needs no new generation. A new owner/claim operation is itself checked against remaining space and can reject at exhaustion; finite counters do not promise unlimited replacements.

## Allowed loss: reserve now, implement in 5.6

`AllowLoss` changes delivery eligibility, not accepted recording or acknowledgment mode. Recover-from-log stays default; `acknowledgment = "none"` alone never permits skipping. A Source may mix recover-from-log and loss-enabled inputs, with one Source-wide acknowledgment mode. Both modes must support the rules below when 5.6 is admitted.

### Admission and safe reads

A recover-from-log producer still rejects `QueueFull` when the next acceptance would exceed K logical credits. For a loss-enabled input, producer admission bypasses that credit-window test but still records every accepted message, enforces owner/ID/schema checks and rejects `LogFull`/counter exhaustion. The producer never advances consumer credit, overwrites receipts or creates loss commitments.

Loss-enabled consumers use the **immutable producer log**, not reusable ring descriptor bodies. Producers omit descriptor publication for those bindings; logical ring capacity K defines the freshness window, not a credit-based acceptance limit. The log's committed-tail atomic and validated immutable destination records establish acceptance. A second stamp read around a racing ordinary descriptor copy would not make that copy safe. No descriptor bytes are concurrently reused by a reader under this loss path.

At a validated finite cut, discover the last accepted Queue sequence A. Compute the oldest retained delivery-window sequence `L = max(1, A - K + 1)` with checked subtraction. If the next unprotected sequence r is below L, the stale prefix `[r, L-1]` is eligible for a gap. Accepted history remains in the log for replay. An unprotected candidate stays Unknown until bounded scanning establishes A at this cut; finding its oldest message alone does not establish its freshness. A committed protected head/anchor is delivered without reclassifying it as stale. The current log has no per-Queue random-access index: discovering A and positioning the anchor may require bounded incremental routing scans. This design promises neither O(1) cold catch-up nor a new safe index.

### Gaps, protection and notification

Prepare the immutable candidate at L, then commit the exact `DeliveryGap{queue, r, L-1}` together with a **protected resume anchor** at L. New arrivals cannot make that anchor eligible for another gap before its first issuance. This prevents endless gaps without a message when the producer outruns its consumer. On that input's next selection, deliver the anchor before considering another stale range. Policy can still select another input in the meantime.

An issued acknowledged message remains protected across release, close and replacement until exact acknowledgment. Its protected pending head is eligible before a new loss range regardless of newer A. In acknowledgment-free mode, the borrowed immutable bytes remain valid until the existing borrow ends; loss applies only to future, unissued eligibility. Unselected tentative candidates are not protected until committed as an anchor or issued.

Store one Source-wide pending gap-notification reference. The owning handle marks a returned notification locally. Until a subsequent successful receive-result commitment consumes/replaces that marker, reopening repeats that gap before selecting again; timeout or unchanged error does not consume it. This is notification settlement, not processing acknowledgment, and adds no public token. In `none` mode, the next successful message result must commit any necessary marker/selected-anchor clearing in a rare loss-settlement image; clearing another input's notification changes Source scalar state only and leaves that input's anchor intact; ordinary message delivery still has no per-message image. A gap can repeat after interruption, so applications must treat its Queue/range identity idempotently. No exact execution trace is promised.

Gap notification does not spend a message budget, advance a RoundRobin/tie cursor or commit a random draw. Committing a gap discards tentative RoundRobin/tie cursor, fair-round/budget and PRNG after-state. The next fresh selection reruns from committed scheduling state against its newly resolved ready set; the gap does not reserve that input's next turn. Its protected anchor ensures no repeated loss on that input before that message. Overflow or invalid committed data returns an error rather than an invented gap.

### Resolution is not certification

Keep per-input **resolved-through** and **certified acknowledged-through** positions distinct. A gap resolves skipped delivery, never application processing. Required mode can acknowledge individual later deliveries, but `QueueWriter::acknowledged_sequence()` retains its existing conservative contiguous processed-prefix meaning: after the first lost sequence that prefix cannot cross the hole. Preserve exact later receipts separately. Do not relabel a resolved/skipped position as acknowledgment, and do not silently add a richer producer progress API in this step.

ACK-required replacement resumes committed resolved/protected progress. Recover-from-log plus `none` keeps its current replay-from-beginning behavior. Each committed gap installs `restart_floor = max(old_floor, gap.last + 1)` in its input row. Clearing a notification or consumed anchor never clears/decreases that floor. New AllowLoss plus `none` resumes from that floor and any remaining protected anchor, preserving declared gaps; later unacknowledged deliveries can repeat after reopening. Without a prior committed gap it can start from the beginning. This is an explicit property of the selected loss policy, not a change to the default unacknowledged contract.

Receipt/gap state and terminal-resolution resources are preallocated, so acknowledgment, release, gap settlement and replacement require no new message-log capacity. Acceptance still stops at the finite log bound. Rotation, retention and reclamation remain milestone 8.

## Admission and implementation sequence

| Step | Newly admissible behavior after qualification | Still rejected |
| --- | --- | --- |
| 5.1 | None; review only, current format 3.0. | Existing unsupported multi-input, fair/random and loss combinations. |
| 5.2 | Format-4 Source owner, one or several Strict or RoundRobin inputs; both acknowledgment modes; Spin, Binary and recover-from-log. | Fair, WeightedRandom, AllowLoss, other waits/storage/fan-out. |
| 5.3 | Expanded interruption/replacement/independence evidence for that same profile. | Same policy boundaries. |
| 5.4 | Ranked Fair message budgets under this contract. | WeightedRandom and AllowLoss. |
| 5.5 | WeightedRandom with recorded effective seed and specified arithmetic. | AllowLoss. |
| 5.6 | AllowLoss and mixed-input delivery policies, explicit gaps/anchors and honest processing watermarks. | Notification waits, reclamation and Publishing execution. |
| 5.7 | Public multi-process lesson and full supported-profile qualification. | Features assigned to later milestones. |

TOML keeps existing keys. Step 5.2 extends the selection vocabulary with `round_robin` and the priority range noted above. File/programmatic validation must agree; invalid seeds, priorities, zero/excess membership, unsupported combinations and resource overflow reject before creating message resources, sealing an invalid plan or repairing incompatible bytes. Frozen catalog metadata can still describe future topology; it is not operational admission. Exact schema caching and public header/copy behavior remain part of every new path.

### TOML review fragments and errors

This is a **planned configuration fragment**, not a runnable 0.5.1 example. It assumes the named producer and consumer Tasks exist in the complete plan. It becomes admissible with Fair in step 5.4:

```toml
[[source_sets]]
name = "work"
owner = "worker"
selection = "fair"
acknowledgment = "required"

[[queues]]
name = "fast"
producer = "feed_a"
source_set = "work"
priority = 2

[[queues]]
name = "slow"
producer = "feed_b"
source_set = "work"
priority = 1
```

With continuously ready inputs this requests `fast, fast, slow` each fair round. To review the later random policy, change selection to `weighted_random` and add `random_seed = 0` to the Source table; probabilities are then 2/3 and 1/3 under that readiness set. Do not add `random_seed` to the Fair fragment.

For the new policy, set `selection = "round_robin"` and omit `random_seed`; the fragment then requests `fast, slow, fast, slow` when both inputs stay ready, despite their unequal priorities. Step 5.2 recognizes and implements this string with its enum/wire support; 0.5.1 did not recognize it. Today, a complete plan requesting the already recognized Fair/WeightedRandom still returns `UnsupportedPolicy`. On an admitted future implementation, priority zero for those policies or a seed on another policy returns `InvalidArgument` from programmatic registration; malformed file settings fail with `InvalidConfiguration`. An explicit TOML seed above `INT64_MAX` is not representable by the TOML integer type. File diagnostics retain the offending key/path; failure must not silently choose Strict, clamp a weight or generate a replacement seed.

## Required qualification

Design-only 5.1 made no speedup claim. Step 5.2 qualifies current Strict/RoundRobin paths with public tests, actual interruption, the primer, focused cost guards and matched measurements. Implementation steps must provide the following focused checks or matched measurements in their own PRs.

| Area | Required evidence |
| --- | --- |
| Selection | Plain RoundRobin equal turns despite unequal priorities, all-empty polls, empty/rejoining members, actual selected cursor, earlier unknown contenders, pinned repetition, release/reissue, committed uncertainty, restart and singleton fast path; explicit Strict priority/FIFO/tie examples, including A/H/B preemption; Fair ranked quotas, idle return/reset and lazy epochs; deterministic weighted intervals, seed vectors, rejected draws and singleton no-draw. State exact readiness for golden cases. |
| Shared streams | Interleaved records for different Queues on one producer, independent cursors, oldest-candidate retention, finite-cut continuation under a continuously growing stream, unknown versus empty and total 32-record probe bound. |
| Processing | One Source-wide pin across all inputs; released protected heads on several inputs; exact stale/foreign tokens; no duplicate credit; separate per-input acknowledgments, owning copies and borrow invalidation. |
| Interruption | Stop before/after image, selector, partial Source/input/group/receipt/gap installation, applied and every hint. Reuse alternating slots, recover repeatedly and repair all-input hints even when already applied. An uncertain committed issuance charges once; a committed ACK never becomes redelivery. |
| Ownership/resources | Partial claim unwind, Process/Thread/parent/fork rejection, cold replacement, full logs/progress bounds, generation/issuance/round limits, checked aggregate reservations and unknown format/feature rejection without mutation. |
| Loss | Producer acceptance beyond K without consumer writes, immutable read safety, exact gaps, pending notification repeat, protected anchors, released pins, mixed delivery modes, no false certified watermark, None restart floor, full-log settlement and loss/acceptance crash boundaries. |
| Independence | Established disjoint Sources continue while this Source is paused/full/recovering or administration is held; no global fallback gate. Shared producer owners remain explicitly coupled. |
| Local cost | Allocation/native-call/Session-gate/PID guards, no per-message topology/history rebuild or mapping growth; count input checks, total routing records, group/row writes and reset work. Preserve direct one-input dispatch within the new engine. |

The first multi-input implementation supplies basic mutation/crash checks; [step 5.3](milestones/milestone-5.md#step-53-recovery-qualification), framework **0.5.3**, expands actual process-interruption, restart and independence evidence for that same profile. Before enabling a policy, pin its codecs, malformed-byte cases, reset/seed behavior and teaching tests.

Freeze integrated milestone-4 `9dd8aadf6100fe395fd13bcaaa34b0c50949e348` / **0.4.43** as the same-host one-input regression baseline for upcoming implementation measurements. Existing [0.4.42 final results](../benchmarks/results/milestone-4-final-qualification/README.md) retain their original source/hosts and are not a substitute for matched controls on a new host.

Measure 1/2/4/8 inputs, shared and distinct producer logs, all-ready/mostly-idle/skew/bursts, both acknowledgment modes, plain RoundRobin/priority/weight combinations and delayed consumers. Lead with completed aggregate throughput and **per-input** latency/service share; aggregate rates can hide starvation. Keep delivery, consumer ACK-return, skipped ranges, scheduled lateness and cold recovery separate. Compare compatible one-input cases with pinned nanomsg and label multi-input/buffering/recording differences. Linux drives acceptance; retain Mac regression coverage and every unfavorable attempt. No hosted timing thresholds or new hard latency promise are introduced.

Store future raw benchmark data on the NAS with hash-verified catalogs before publishing compact results, following the [archive policy](../benchmarks/results/README.md). The [milestone plan](milestones/milestone-5.md) owns the step sequence; the [primer](primer.md) adds runnable multi-input examples only when those APIs work.
