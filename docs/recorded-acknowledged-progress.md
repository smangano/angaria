# Consumer-owned Source progress

Framework **0.5.7**, milestone step **5.6**, extends the Source progress owner with configured allowed loss, protected resume anchors and repeatable gap notifications. Its inputs share one scheduling state and, with required acknowledgment, **one active Delivery pin**. Each input retains its own receipt ledger, transport credit and certified processing position. See the [public runtime](public-runtime-admission.md), [selection contract](source-selection-contract.md) and [runnable lesson 19](../examples/primer/19_source_selection.cpp).

Plain RoundRobin gives ready inputs equal message turns. Strict chooses the highest ready priority. Fair chooses the highest ready priority with allowance and replenishes when ready inputs have used their turns. Strict and Fair rotate ties using a separate cursor per priority group. WeightedRandom, enabled in **0.5.5**, draws among ready inputs using priorities as weights. All four support both acknowledgment modes, mixed recover-from-log/AllowLoss inputs and the [receive wait policies](endpoint-waits.md). Loss changes delivery eligibility while retaining every accepted message for replay.

**Transport credit** permits another producer send. **Acknowledgment** certifies that the application processed one exact Delivery. Neither removes immutable accepted messages or reclaims recording capacity. A Source operation image commits processing independently of producer acceptance and the Session administrative journal.

## Binding and ownership

All connections of a Source bind the same `source-N.progress.ang` file, including acknowledgment-free Sources. None reserves no processing receipts; its loss-enabled inputs reserve gap ledgers in addition to control and binding state. Ordinary None reception writes no progress image. A committed gap or the first successful result that settles its notification/anchor uses a rare loss image. Transport credit remains a monotonic connection atomic, distinct from the loss restart floor. Required mode derives peer-visible credit and acknowledgment hints from committed input rows.

Opening acquires the actual Source progress inode claim, validates every immutable binding and acquires input connection claims in Queue-ID order before Source progress mutation. The claim's captured inode identity must match its opened mapping. A supplied stale Task claim is rejected before selected-image repair. All claims are retained until close; failure unwinds partial local acquisition. Process/Thread/parent ownership and early fork rejection remain required. A paused owner is not displaced by a timeout.

Each input has an independent cursor and oldest candidate. Inputs sharing a producer reuse its reader and validated metadata within that Source, without sharing their delivery positions. Finite producer cuts and a total 32-record probe budget distinguish incomplete scanning from empty input. No normal operation obtains the Session gate, rebuilds topology, creates a mapping or allocates a new ledger.

## Encoding and installation cost

PR #76's hot-path optimization encodes the canonical operation image once, directly into its final row slices. Ordinary installation copies those encoded slices into working rows; recovery uses the selected mapped image after validating it under the retained Source claim. Both retain the same partial-write checkpoints, selector/applied ordering and reserved-zero bytes. Normal dependent-hint repair reuses the successfully committed input after-state, while attachment and uncertain outcomes reload authoritative progress.

That optimization retained the Source progress 2.0 layout and nominal mapped-byte copies; step 5.6 now uses progress 3.0 below. The saved work is repeated field encoding, temporary row arrays, state getters and generic one-input scheduling. The [matched qualification](../benchmarks/results/milestone-5-source-hot-path/REPORT.md) measures actual latency and throughput against both the earlier PR head and milestone 4. Public API behavior is unchanged; primer lesson 19 remains the runnable selection example.

## Bounded progress operations

Normal issuance, acknowledgment and release now ask the progress owner to construct their updates from its already validated Source/Input caches. Each method checks the bounded request: owner/actor/token, selected input, next sequence and capacity, protected reference, scheduling cursor and generation/issuance limits. It derives unchanged fields from owned state instead of accepting and revalidating a complete caller-supplied image. Generic cold/fixture image commits retain full validation and use the same private publication/install core.

ACK and release validate the live mapped receipt before writing. A prepared image accompanies an uncertain result so settlement retains its exact token and timestamp; a known precommit rejection cannot retain a new delivery pin. The bounded-update optimization preserved ownership, selected/applied ordering, partial-write checkpoints and terminal-generation reservation. The current loss format and additional anchor reservations are specified below. The [reader/progress qualification](../benchmarks/results/milestone-5-reader-progress/REPORT.md) records the bounded-update implementation before the receipt comparison below. A normal receive/ACK pair needs no Input getters and one receive snapshot getter; each report's counts describe its measured source.

## Active-pin receipt validation

The progress owner privately retains the active pin's complete canonical **64-byte encoding** and the image's committed generation. It obtains those bytes from the validated or internally derived operation image when committed installation finishes. It never learns expected bytes from the live working receipt. Generations never wrap and each issue or actor replacement advances one, so matching the current generation also binds the already checked token's input, sequence, actor, issuance and captured time. The cache holds only one pin, independent of input count or ledger size.

Before ACK or release writes anything, the owner checks the exact Delivery token and cache binding, then compares the entire live receipt row with those private canonical bytes. Any differing byte, including a timestamp flag or reserved padding, returns `IoError` without normalizing the row. Only a successful comparison permits reuse of the decoded fields already present in Source state. An active pin necessarily has an Issued receipt with that Source actor, pin issuance and dequeue time, and no acknowledgment time; image validation and bounded issuance establish this invariant. No separate decoded-receipt object or duplicate token-key cache is maintained. Explicit receipt inspection and cold image/working-state validation continue to decode and validate stored bytes fully.

Successful issue, ACK, release and generic image installation refresh or clear the cache with their committed pin state. A known failure before selector publication retains the previous pin and its cache. Selector-committed uncertainty invalidates the cache until settlement; recovery clears it before validation and rebuilds it from the selected canonical image after successful validation/repair. Failed recovery leaves it invalid. Attachment/replacement follows those same generic-commit and settlement paths, so an earlier issuance cannot supply a later pin's receipt.

This replaces repeated receipt decoding and semantic checks on normal resolution with a full live-byte comparison; it does not omit the mapped read or weaken receipt corruption detection under the existing exclusive-owner model. It adds one fixed private encoding copy and a generation marker, reusing the existing decoded Source pin fields, with no ledger-sized cache, allocation, mapped-format change or additional mapped write. The 64-byte read and nominal mapped-state copy counts remain unchanged. Focused diagnostics distinguish full receipt decodes from live comparisons; latency and throughput gains require a matched measurement rather than a claim based on instruction counts alone.

The comparison uses `std::memcmp` with the complete fixed receipt length. [GCC 13's equality algorithm](https://gcc.gnu.org/onlinedocs/gcc-13.3.0/libstdc%2B%2B/api/a00413_source.html#l01213) selects its memory-comparison specialization for integer/pointer element types; `std::byte` is an enum. An explicit byte comparison avoids relying on a later compiler optimization of the generic loop. The generated instructions and end-to-end benefit still depend on the compiler and measured workload.

The [receipt-cache qualification](../benchmarks/results/milestone-5-receipt-cache/REPORT.md) records the actual result: Linux Required throughput improves by less than 1% at each of the three matched payload sizes. None throughput and macOS ARM64 regressions remain visible. Removing receipt decodes is a deterministic work reduction, not evidence that the remaining end-to-end cost has been removed. The public API and primer examples retain their existing behavior.

## Source progress file 3.0

This replaces progress 2.0, within native Session **5.0**, connection **5.0**, and unchanged producer-log header **3.0** / Publication encoding **1**. Earlier bindings reject before repair or mutation. Synchronization remains revision **2**, with qualified eight-byte native atomic words. Integers are little endian; explicit presence flags distinguish absent UTC events from epoch zero and negative nanosecond values.

The first 4 KiB contains a 256-byte immutable header, atomic selected generation at **256**, and atomic applied generation at **512**. Header fields are:

| Byte offset | Width | Meaning |
| ---: | --- | --- |
| 0 | 8 bytes | `ANGAPROG`. |
| 8 / 10 | u16 each | Progress major/minor 3/0. |
| 12 | u32 | Control area length, 4,096. |
| 16 / 24 | u64 each | Session identity high/low. |
| 32 / 34 / 36 / 38 | u16 each | Consumer Task, Source, selection code (Strict 1 / Fair 2 / WeightedRandom 3 / RoundRobin 4), acknowledgment (required 1 / none 0). |
| 40 / 48 | u64 each | Input count N and priority-group count G. |
| 56 / 64 / 72 | u64 each | This file's device, inode and complete length. |
| 80 / 88 / 96 / 104 / 112 / 120 | u64 each | Membership, Source state, input rows, group rows, image slots and receipt-area offsets. |
| 128 / 132 / 134 | u32 / u16 / u16 | Native ABI profile, synchronization revision 2 and atomic width 8. |
| 136 / 144 / 152 / 160 | u64 each | Features (Source 1, plus required-ACK 2), receipt count, recorded effective seed (zero outside WeightedRandom), topology revision. |
| 168 / 176 | u64 each | Gap-area offset and total reserved gap-entry count. |

Other immutable header bytes are zero. A 128-byte membership row records Queue/producer IDs at 0/2, priority at 4, delivery code at 5 (RecoverFromLog 1 / AllowLoss 2), connection generation at 8, connection device/inode at 16/24, producer device/inode at 32/40, publication capacity at 48, receipt offset at 56, encoded priority-group index at 64, and gap-ledger offset at 72 (zero for no-loss inputs). Reserved bytes are zero. Encoded indices use zero for no index and ordinal plus one otherwise.

Geometry is checked before bootstrap:

- Membership starts at 4,096; Source state follows N × 128 bytes.
- Source state is 128 bytes; N input rows of 128 bytes follow.
- G group rows occupy 16 bytes each. Strict and Fair group present priorities in descending order. RoundRobin and WeightedRandom have **G=0**.
- Two 512-byte operation images start at the next 64-byte boundary.
- Receipt storage starts at the next 4-KiB boundary. Required mode reserves `64 * sum(P_i)` receipt bytes, where P_i is each input producer's publication-capacity bound; None reserves no receipt rows.
- Gap ledgers follow receipts. Each AllowLoss input reserves `64 * P_i` bytes in both acknowledgment modes; no-loss inputs reserve none. Every gap skips at least one previously unskipped sequence, so the publication bound also bounds its gap-entry count.

`progress_layout()` is the common checked sizing helper. It computes geometry without inventing inode identities; creation/opening separately require real bindings. Public bootstrap preflights all Source reservations and aggregate recorded-resource bytes before creating the first unpublished resource. Physical reservations do not promise prefaulted RAM.

### Mutable state and images

The Source row contains actor incarnation, issuance, encoded pinned input, pin sequence/issuance and dequeue presence/time at offsets **0/8/16/24/32/40/48**. The RoundRobin cursor is at **56**. The Fair round at **64** starts at 1 on the first required-mode Fair attachment. The random state at **72** starts at the immutable effective seed on the first required-mode WeightedRandom attachment. A Source configured with one input retains that seed throughout its lifetime. Outside their respective attached profiles those fields are zero. The pending gap-input index and 1-based ledger entry are at **80/88**. Reserved follow-up-generation debt is at **96**; bytes **104–127** are zero. A notification identifies a committed gap independently of its input's protected anchor.

An input row contains acknowledged/resolved/credit at **0/8/16**, protected pending sequence/log offset at **24/32**, Fair budget round and remaining allowance at **40/48**, last-ACK presence/time at **56/64**, first lost sequence, restart floor and committed gap count at **72/80/88**, and a u64 anchor-pending flag (0 or 1) at **96**. Bytes **104–127** are zero. The flag distinguishes a gap anchor that has not yet issued from an issued message retained for release/redelivery. Budget fields are zero before the input first issues and under all profiles except required-mode Fair. A tagged row cannot be ahead of the Source round and its remaining allowance must be below its configured quota. An older tag gives the input its fresh quota for the current round. No-loss acknowledged and resolved positions agree. A gap advances resolved-through while the certified prefix cannot cross the first loss. Required credit may be one sequence ahead of resolution, with that head protected. A newly committed anchor is protected at `resolved + 1` before its credit is returned. A None loss row records its gap resolution and restart floor without persisting ordinary message progress. A 16-byte group row stores its encoded last selected input at **0**, then zero padding.

A 64-byte receipt stores Pending/Issued/Acknowledged (0/1/2) at **0**, latest actor/issuance at **8/16**, timestamp flags at **24**, dequeue/ACK UTC at **32/40**, then zero padding. Receipt bytes alone never prove acceptance: the endpoint validates the immutable producer record. Release retains issuance/dequeue history while restoring Pending. `receipt()` derives Lost (3) from a committed gap ledger; Lost is never written into individual receipt rows. A lost sequence must have an otherwise zero live receipt row, and its range must not cover a previously issued message. Exact later ACK receipts remain available even when the conservative certified prefix cannot advance.

Each 512-byte image contains generation at **0**, Session high/low at **8/16**, Source/consumer/selection/ACK at **24/26/28/30**, optional input/group indices at **32/40**, changed receipt sequence at **48**, and changed 1-based gap-ledger entry at **56** (zero changes no gap). Complete after-states occupy Source **64–191**, input **192–319**, group **320–335**, and receipt **336–399**. A changed gap occupies **400–463**; remaining padding is zero. Unused target states are canonical zero encodings. Ordinary operations change one input and at most one group/receipt; gap commitment changes one input and one gap row, without scheduling changes. A None notification-only settlement can change Source scalar state without changing any input. No operation copies all N ledgers.

Each 64-byte gap entry stores first skipped sequence, last skipped sequence, protected anchor sequence and immutable log reference at **0/8/16/24**; bytes **32–63** are zero. Entries are appended in strictly increasing, nonoverlapping sequence order. The anchor is exactly `last + 1`. The last entry establishes its input's restart floor and, while anchor-pending, its protected reference.

## Commit and recovery

Prepare and validate the complete return view/token and absolute after-image locally. Write the inactive slot, then publish its generation using `AtomicWord::publish_control`. **Selector publication commits the operation.** Its stronger barrier orders image reuse and dependent row installation; release/acquire alone is not substituted.

Install the selected absolute rows and Source state, then publish applied generation. Finish installation before another operation reuses a slot. Before selector publication an interrupted image has no authority; afterward its complete after-state is authoritative despite partial gap/input/group/receipt/Source installation or an interrupted return. Never promote an inactive image because it appears complete. Invalid contexts/counters fail the affected Source closed.

**Applied means installed, not hints published.** Opening and uncertainty settlement reconcile every input's credit, acknowledgment and incarnation hints, including inputs absent from the last image. Ordinary successful operations repair only the selected input. None preserves its existing atomic credit while replaying; a loss row can raise it after a gap, but cannot lower already returned credit.

A fresh issue reserves a terminal-resolution generation and commits the applicable cursor, Fair debit and round advance, or WeightedRandom after-state with the pin. The finite-cut selector alone knows the ready set. It provides the proposed random state after all draws, including rejections. The progress owner commits it without scanning again. Pin repeats, ACK and release leave scheduling unchanged. Existing pins remain resolvable when fresh issuance is exhausted. A replacement interrupted before its candidate incarnation is exposed reuses that selected candidate. Issuance, Fair rounds and protocol generations never wrap.

For Sources containing AllowLoss inputs, reserved follow-up debt is explicit: Required reserves two generations per unissued gap anchor (issuance and terminal resolution), plus one for an active pin. None reserves one per anchor plus one for a pending notification. An unrelated fresh operation cannot spend this debt. Issuing a Required anchor consumes one reserved generation and retains its terminal obligation. None can clear another input's notification using a Source-only image while retaining that input's anchor debt. Consuming both marker and selected anchor can settle both in one image. New attachment also checks the remaining budget and may reject at exhaustion; already selected-image repair needs no new generation. No-loss Sources retain their existing terminal-generation checks and zero loss debt.

The reachable-state counter invariant also bounds follow-up issuance: at an idle Required Source, generation G is at least `2 * I + 1` for current-actor issuance I, and at least `2 * R - 1` for persisted Fair round R. Gap images increase G without increasing I or R; owner replacement resets issuance. Reserving generation capacity therefore also leaves issuance/Fair capacity in supported states, without another hot-path scan or counter-debt structure. None local rounds are bounded by fixed accepted-log capacity and reset on reopen. Reassess that bound when log growth/rotation is introduced; deliberately forged maximal-counter fixtures are not ordinary reachable execution histories.

Cold recovery validates all committed gap entries, input floors/anchors and the exact aggregate debt before writing. It validates inputs absent from the final image too. When selected equals applied, the installed changed gap must still equal the selected image.

Every 64-bit value is a valid intermediate generator state. Header binding and selected-to-installed image checks verify the seed context and detect disagreement between copies. Recovery cannot reconstruct the prior readiness decisions or infer corruption from the numerical value of a multi-input Source's advanced random state alone.

## Delivery and lifecycle

Required mode returns one `Delivery`. Repeated receive returns that pin before probing another input. Exact ACK advances only its input's resolved position, advances its certified prefix only before the first loss, and clears the pin/protection; release clears the active pin while keeping that input's head protected Pending. Several released input heads can coexist, but only one Delivery is active. Another input may win the next policy choice.

Close releases an active pin before relinquishing ownership. Explicit close failure keeps the live handle available for retry. Replacement settles selected progress, repairs all hints and restores a predecessor pin to protected Pending. Cold cursor reconstruction can scan affected retained prefixes; ordinary delivery uses retained forward cursors. Stale/foreign tokens cannot complete another issuance.

An unchanged failure preserves an acknowledged pin and borrow. A committed uncertain operation invalidates the old borrow until receive/close settles its Source, without redrawing selection or redelivering a committed ACK. Successful ACK, release or close ends the borrow. Owning copies preserve the complete observed header, bytes and decoding context.

None returns `MessageView` without a token. The next receive attempt, including timeout/error, ends its preceding borrow. Reopen resets its local scheduling cursors. RecoverFromLog replays from the beginning. AllowLoss reopens from its committed restart floor, if any, retaining an unissued protected anchor; subsequent unacknowledged messages can repeat. A returned gap repeats on reopening until another successful receive-result commitment clears or replaces its notification. Timeout or an unchanged failure does not consume that marker. Returned transport credit remains monotonic. Neither mode implies power-loss durability, log growth or reclamation.

## Qualification

[Source storage tests](../test/test_recorded_progress.cpp) use independent golden bytes and actual partial installation. [Loss progress tests](../test/test_recorded_loss_progress.cpp) cover gap bytes, selected/installed repair, None settlement, unchanged-ledger corruption and reserved follow-up generations at exhaustion. [Transport tests](../test/test_recorded_acknowledged_queue.cpp) cover selected-image repair, real process interruption, exact tokens, full logs and counter exhaustion. [Public examples/tests](../test/test_public_multi_source.cpp) cover 1/2/4/8 inputs, shared/distinct logs, RoundRobin, priority preemption and lifecycle behavior. Focused guards require no hot allocation, Session gate, native metadata/mapping/growth work or Linux PID queries. Matched independent-process measurements report delivery latency, completed throughput and consumer ACK-return separately.

Fair and WeightedRandom first used the existing selection codes and reserved fields in Source progress 2.0. Progress 3.0 adds delivery-policy bindings, gap geometry and loss semantics; older Source progress formats are rejected before access. The [pre-5.2 progress-1.0 documentation](https://github.com/smangano/angaria/blob/9dd8aadf6100fe395fd13bcaaa34b0c50949e348/docs/recorded-acknowledged-progress.md) remains historical evidence.
