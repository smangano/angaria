# Milestone 5 Source Queue Sets

This is the reviewed development sequence for receiving from several Queues through one consumer-owned **Source Queue Set**. A selection policy chooses the next input while preserving each Queue's order. Step **5.2** implements Strict and plain RoundRobin. Step **5.3** expands interruption, restart and connection-independence qualification. Step **5.4** adds ranked Fair message budgets, and step **5.5** adds WeightedRandom in both acknowledgment modes. Step **5.6**, framework **0.5.7**, adds configured allowed loss, protected resume anchors and exact gap notifications. Step **5.7**, framework **0.5.8**, completes the public multi-process example and qualification review.

Milestone 4 reached `main` through [PR #74](https://github.com/smangano/angaria/pull/74), integration commit `9dd8aadf6100fe395fd13bcaaa34b0c50949e348` / **0.4.43**. Staging branch `milestone-5` starts there; `milestone-5-1` carries the [step-5.1 selection/progress contract](../source-selection-contract.md) at **0.5.1**. That design-only step changed no runnable policy or native format. Branch `milestone-5-2` implements the reviewed first profile at **0.5.2**, with native 4.0 and shared Source progress 2.0. Use the step branches below for PRs targeting staging. The first milestone-5 PR uses **0.5.1**; assign later build numbers when their PRs are created under the [versioning policy](../../ROADMAP.md#versioning). Split a step if its change becomes too large to review.

The [independent messaging protocol](../independent-messaging-protocol.md) supplies the ownership and recovery foundation. The [configuration contract](../configuration.md), [public interface status](../public-interface.md) and [glossary](../glossary.md) distinguish available behavior from planned declarations. Configuration remains TOML through the common cpptoml loader.

## Scope and invariants

- Each Queue has one producer Task and one owning Source. One Task may own several Sources or send through several outgoing Queues sharing its producer log.
- Setup records a bounded, frozen membership and resolved policy before messaging admission. Existing Process/Thread claims, parent claims and fork rejection remain authoritative; this milestone does not add online topology editing.
- Keep one progress and scan cursor per input Queue, including when inputs share a producer log. A cursor identifies the already examined or delivered position for that input. Sharing one cursor between inputs can skip another Queue's messages.
- An acknowledged Source has **one Source-wide pin**: its one outstanding `Delivery` and exact token. Repeated receive returns that same delivery without selecting again. Do not implement multi-input delivery by exposing an independent pin for every input.
- An acknowledgment-free Source returns `MessageView` without a processing token. Its existing borrow ends at the next Source receive attempt, including an empty attempt, or close. Copying preserves the observed `MessageHeader` and exact decoding context.
- The consumer owns scheduling and processing progress. Normal receive, acknowledgment, release and ID/send/status work acquire no Session administrative gate and write no common message journal or Session sequencing counter.
- Transport credit permits further sends; acknowledgment certifies processing. Neither acknowledges another input nor erases accepted messages. Per-Queue order, producer-owned acceptance and immutable replay remain intact.
- Preserve the specialized one-input path. Selection cost may depend on configured input count and newly committed routing work; it must not repeatedly scan retained history or rebuild topology.

Several outgoing Queues of one producer Task still share that Task's issuer, recording owner and producer serialization. Per-input cursors do not promise independent producer ownership for Queues sharing a log.

## Review steps

| Step | Branch | Scope | Exit evidence |
| --- | --- | --- | --- |
| 5.1 | `milestone-5-1` | Review multi-input ownership, selection, progress and policy semantics. | Specify the decisions below, supported combinations, capacity/layout changes and failure/performance tests before enabling a new runtime. This is design work with no measured speedup claim. |
| 5.2 | `milestone-5-2` | Implement bounded per-input state, plain RoundRobin, and Strict selection with round-robin ties. | Public calls receive from multiple producers without reordering any input. Validate setup and unsupported combinations before mutation; qualify empty/rejoining inputs, priority-independent cyclic turns, deterministic ties, one Source-wide pin and the one-input fast path. Run focused selection-cost checks and matched end-to-end measurements. |
| 5.3 | `milestone-5-3` | Qualify multi-input acknowledgment, release, close, restart and independence. | Actual interruption repairs committed progress and derived hints for every input. Stale tokens reject, pins redeliver correctly, credit never returns twice, and unrelated established connections remain usable. Measure recovery separately from resumed messaging. |
| 5.4 | `milestone-5-4` | Implement proportional-budget fairness. | Implement the reviewed budget units, reset and empty-input rules with exact reference cases. Demonstrate configured service shares and bounded selection work; measure per-input latency and throughput under skewed loads. |
| 5.5 | `milestone-5-5` | Implement weighted-random selection. | Implement reviewed weight, effective-seed, draw and restart rules. Exact fixtures verify reproducible choices under specified readiness; appropriate statistical checks cover expected shares without asserting a starvation bound that the policy does not provide. Measure selection cost and end-to-end behavior. |
| 5.6 | `milestone-5-6` | Implement configured allowed loss under the producer-owned recording protocol. | Qualify visible gap ranges, protected issued pins, mixed delivery policies, replay, credit and interrupted loss progress. Programmatic and TOML admission agree. Measure delayed-consumer catch-up and live costs against recover-from-log controls. |
| 5.7 | `milestone-5-7` | Finish the public multi-input example, primer and qualification. | Independent producers feed one Source through actual public APIs. All supported selection/delivery/acknowledgment combinations pass order, progress, replacement and capacity checks. Complete Linux-first performance evidence, macOS ARM64 regression coverage and the milestone completion review before integration. |

Every implementation PR runs either a focused performance unit test or a full matched benchmark against nanomsg, appropriate to its change. A new usable messaging path or material delivery-policy change requires end-to-end latency and verified throughput. Reuse existing meaningful controls; do not postpone all performance evidence to step 5.7.

## Step 5.1 Design decisions

The [step-5.1 contract](../source-selection-contract.md) reviewed the scheduling and progress decisions below. All four selection policies and configured allowed loss are implemented.

| Area | Required decision |
| --- | --- |
| Plain RoundRobin | Implemented in 5.2: `round_robin` uses one last-selected cursor across all inputs, equal message turns, skip proven empty inputs, resolve earlier unknown contenders and ignore stored priorities. No budgets or RNG. |
| Strict priority | Higher numeric priority first; stable Queue-ID order and one retained tie cursor per present priority group. Finite producer-tail cuts distinguish unknown readiness from empty. Lower groups can starve. |
| Fair budgets | Wiki-compatible ranked service: priority is rank and message quota. Serve higher ready priorities until allowance is spent; reset only when ready inputs have none. Lazy epochs discard unused old allowance without rewriting all input rows. |
| Weighted random | Weight equals priority; specified SplitMix64/unbiased bucket selection over the resolved ready set. Persist draws only with acknowledged issuance; singleton/empty decisions consume none. Reuse the recorded effective seed; None scheduling resets on reopen. |
| Scheduling transitions | Fresh issuance/reissuance charges once; pin repetition, ACK and release do not. Precommit failures consume nothing; committed uncertainty retains its original after-state. Gap notification does not spend message service. |
| Source progress | One Source owner/global pin and plain RoundRobin cursor; independent input cursors and protected pending heads; fixed image updates one input/group/receipt. Reconcile every input on attachment/uncertainty, only the affected input during ordinary progress. |
| Allowed loss | Loss admission bypasses Queue credit but retains recording/LogFull; read immutable log records rather than recycled descriptors. Commit exact gaps with protected resume anchors, repeatable notification and a distinct processing prefix that never certifies skipped sequences. Implemented in 5.6 / 0.5.7. |
| Configuration and admission | Existing TOML/priority/seed vocabulary; checked bounded Source/member/group/image/ledger reservations. Step 5.2 implements native 4.0, Source progress 2.0 and connection 4.0. |

The current configuration contract permits strict priorities 0–255, fair/random priorities 1–255, and a recorded effective seed for weighted random. The requested RoundRobin addition explicitly extends that vocabulary in step 5.2 with `round_robin` / `SelectionPolicy::RoundRobin`; priorities 0–255 are stored but ignored. It is implemented together with its enum/parser/wire support in 0.5.2. The design review includes planned TOML/error examples.

The design must distinguish ordinary empty inputs from an input that requires recovery or has failed validation. Specify the Source's error and settlement behavior; do not silently skip a corrupt input to claim progress. Preserve independently owned connections without promising that one consumer can continue a Source whose own authoritative progress is invalid.

Before 1.0, a necessary breaking layout change requires fresh development Sessions and explicit version rejection. This step does not introduce old-format readers or a parallel transport engine.

## Progress and recovery qualification

A **Source operation image** records one consumer operation's selected after-state so a replacement can finish an interrupted installation. Extend that mechanism for bounded scheduling changes and the selected input's progress; avoid copying every input's full ledger on every message. The design review fixes the required layout and commit boundaries before step 5.2 exposes multi-input behavior.

Step 5.2 needs basic pin, token and progress correctness, including interruption checks on both sides of new commit points, to expose a usable Source. Step 5.3 expands actual process-interruption and failure combinations; it does not defer correctness of the first implementation.

At minimum, the tests demonstrate:

- Per-Queue FIFO order when several producers are ready, when inputs become empty, and when several inputs refer to one producer log. No input skips another input's committed records.
- One outstanding acknowledged delivery across the whole Source. Receive repetition, release, acknowledgment, close, replacement and owning copies retain their current header/lifetime rules.
- Monotonic credit and separate committed processing watermarks per input. Acknowledging one input does not certify another; repeated recovery cannot return the same transport credit twice.
- Interruption before and after selection/progress commitment, installation and hint publication. Recovery repairs every owned input's derived credit/acknowledgment hints, including inputs absent from the last selected operation image.
- Producer exit or pause before/after acceptance and descriptor exposure, a slow/full input, full message storage, stale claims, parent/Thread ownership and counter exhaustion. Measure affected-owner recovery separately from unrelated live messaging.
- Honest policy behavior: RoundRobin's equal message turns, strict priority's permitted starvation, exact fair-budget transitions and weighted choices under specified readiness. A seeded selector alone does not reconstruct the original availability or execution order; optional execution tracing remains separate work.

## Allowed loss is delivery policy

The retired engine implemented an earlier allowed-loss protocol. The superseded format-3 runtime rejected `AllowLoss`; step 5.6 implements it in the current format-5 runtime, rather than inheriting the retired engine's protocol.

Allowed loss permits a consumer to skip eligible stale deliveries and report a **gap**, an explicit Queue sequence range that was skipped. It does not imply message acceptance without recording or erase accepted messages from replay. Selecting `acknowledgment = "none"` does not enable loss.

For recover-from-log inputs, logical credit rejects a new send when its Queue is full. Allowed loss bypasses that credit admission check while retaining producer-owned recording and `LogFull`. The consumer alone commits its gaps and protected resume anchors. It reads immutable log records rather than racing a reused descriptor. Delivery resolution after a gap remains distinct from certified processing: skipping never certifies that the application processed the message.

Step 5.6 qualifies gap ordering alongside ordinary messages, separate Queues' loss ranges, protected issued pins, loss/release/restart races and full-log progress. Recover-from-log remains the default. Step 5.7 completes the supported cross-product and public multi-process example.

Returning credit, acknowledging or skipping delivery still does not reclaim the producer's reserved log. Growth, rotation, retention and reclamation remain milestone 8, with their own replay/pin lifetime contract. Do not claim unlimited operation from a finite stream test.

## Performance plan

Linux latency and completed-message throughput drive decisions. Keep macOS correct and measure enough regression cases to assess whether its performance remains acceptable. A repeatable substantial regression needs explanation and review; an improvement on every platform, payload and policy is not required.

Freeze the final milestone-4 public one-input measurement as the regression control. Continue the [end-to-end methodology](../end-to-end-qualification.md) and [public-call measurement rules](../public-runtime-performance.md), keeping recording and acknowledgment differences visible in comparisons with nanomsg.

| Dimension | Required coverage |
| --- | --- |
| Input count | 1, 2, 4 and 8, within declared Session capacity; retain one-input cost and latency as an explicit control. |
| Readiness/load | All inputs ready, mostly idle inputs, uneven producer rates, bursts and delayed consumers. Include enough lower-priority traffic to observe its latency and service share. |
| Producer layout | Distinct producer Tasks/logs and several input Queues sharing one Task/log. Measure routing scan work rather than assuming independent per-input cursors eliminate duplicated scanning cost. |
| Processing/delivery | Required and no acknowledgments; default recover-from-log, then supported loss cases after step 5.6. Keep transport delivery, processing completion and skipped deliveries separate. |
| Policy | Plain RoundRobin with unequal stored priorities, Strict with equal/unequal priorities, proportional budgets and random weights, with exact configuration and readiness assumptions recorded. |
| Resources/recovery | Capacity/full-log cases and cold recovery/catch-up, reported separately from warm messaging and selection. |

Lead reports with verified aggregate throughput and **per-input** delivery latency, including the sample-supported tails. Also record per-input service shares/starvation, processing-completion latency where applicable, CPU, polling/scan work and recovery time. Aggregate throughput alone can hide a starved Queue.

Nanomsg is a transport comparison; its buffering, unrecorded/unacknowledged delivery and input-selection behavior do not establish the same policy guarantees. Keep compatible one-input controls and clearly label multi-input workload/semantic differences. Preserve the historical ID/send/status/receive workload if adding a normal successful-send workload without unconditional status lookup; a changed workload is not a measured code speedup.

Use deterministic allocation, bounded-scan and no-Session-gate guards in ordinary CI where they express the required local cost. Retain the existing guards requiring zero direct `getpid` calls and no repeated native metadata work during warmed messaging. Hosted timing measurements retain every attempt and observed range, without noisy wall-clock pass thresholds. Store bulky raw evidence in the [maintainer archive](../../benchmarks/results/README.md), retaining reports, plots, source/configuration provenance, hashes and restore instructions in Git.

## Programmer path and completion

Maintain the [primer](../primer.md), current API status, TOML examples, policy documentation and teaching tests as each step becomes usable. New programs use public Angaria calls directly, explicit configuration and checked results. Compile-only declarations must remain identified as planned rather than presented as runnable features.

The final example adds several independent producers to one consumer's Source, demonstrates supported selection policies, then exercises replacement and the distinction between delivery gaps and processing acknowledgments. Keep its bounds and expected order/share assertions explicit. Extend the existing multi-process example instead of requiring the full milestone-6 Publishing application early.

Completion requires the supported policy matrix, per-input order/progress/recovery evidence, reviewed Linux results and macOS ARM64 regression evidence, the runnable public example, and the primer review. The final exact commit passes Linux x86_64, Linux ARM64 and macOS ARM64 CI; macOS x86_64 remains request-only. Integration into `main` uses a separate PR and the next assigned milestone-5 build number.

Publishing fan-out and the complete five-process application remain milestone 6. Additional waiting/notification policies remain milestone 7. Storage growth/rotation/reclamation remain milestone 8, advanced Fields milestone 9, and complete tools/replay/optional execution traces milestone 10. None is silently enabled by this plan.

[Project roadmap](../../ROADMAP.md) · [Current public runtime](../public-runtime-admission.md) · [Independent messaging protocol](../independent-messaging-protocol.md)

## Step 5.2 implementation

One Source coordinator now owns all input claims, scheduling and the required-mode pin. Source progress 2.0 separates global Source state from input/group/receipt rows and commits a fixed 512-byte image. RoundRobin uses one scalar cursor and no group rows; Strict preserves a tie cursor per present priority group. Shared producer readers retain independent input cursors and finite cuts with at most 32 total record examinations per probe. Required close/replacement preserves scheduling and protected Pending heads; None keeps ordinary per-message persistence out of its path.

Native Session 4.0 / features 0xf and connection 4.0 reject prior development bindings; producer-log header 3.0 / Publication encoding 1 remain unchanged. Read the [public runtime](../public-runtime-admission.md) and [progress wire format](../recorded-acknowledged-progress.md) for exact support and storage. [Lesson 19](../../examples/primer/19_source_selection.cpp) demonstrates both policies with public calls and explicit errors. Basic actual interruption, all-input hint repair, stale tokens and cost guards accompany this implementation; step 5.3 expands restart/catch-up/independence combinations. Performance evidence and CI belong to this PR's exact measured/tested commits.

The [step-5.2 qualification](../../benchmarks/results/milestone-5-source-selection/REPORT.md) retains all 723 predeclared attempts. One-input None throughput is near baseline; Required throughput and latency regress, and shared-log fan-in exposes routing costs. Prioritize reuse of loaded Input after-states and progress-image work in a focused performance follow-up before adding more selection machinery. Preserve the current recovery guarantees; the report distinguishes concrete extra work from unproven cache/I/O hypotheses. Later steps still own broader restart, readiness/service-share, policy and loss coverage.

The [same-PR hot-path follow-up](../../benchmarks/results/milestone-5-source-hot-path/REPORT.md) completes 919 retained attempts. Direct row encoding, encoded-image installation, committed input reuse and a singleton scan path improve matched Linux Required throughput and median latency. P99 and macOS ARM64 costs remain mixed, and the original milestone-4 control still shows a gap. Keep those remaining costs in the performance backlog; the follow-up preserves the Source progress 2.0 format and every recovery checkpoint.

The further [reader/progress qualification](../../benchmarks/results/milestone-5-reader-progress/REPORT.md) retains 727 attempts on the same PR and version. Reusing acquired cuts/fresh record views and deriving bounded issue/ACK/release updates improves Linux Required throughput by 9.2%/5.8%/3.9% against the preceding optimized head, with lower p50 in all six pairs per payload. The independent milestone-4 control retains a 6.5%/5.1%/3.5% Required throughput gap. None throughput and macOS ARM64 results remain mixed; do not treat earlier or other-host populations as matched speedups. Live receipt validation, recovery checkpoints and formats remain intact. The [raw archive catalog and restoration guide](../../benchmarks/results/milestone-5-reader-progress/ARCHIVE.md) retain every original attempt outside Git.

The [receipt-cache qualification](../../benchmarks/results/milestone-5-receipt-cache/REPORT.md) completes 484 final attempts and retains 108 screening attempts separately. All superseded and interrupted evidence is [archived with checksums](../../benchmarks/results/milestone-5-receipt-cache/ARCHIVE.md). Normal ACK/release compares all 64 live receipt bytes with a private canonical copy and reuses decoded Source pin fields. Exact token/generation binding, corruption rejection, recovery and public behavior remain. Linux Required throughput gains are only 0.80%/0.42%/0.56%; None throughput regresses slightly and macOS ARM64 results remain mixed. A separate matched milestone-4 control retains 2.85%/3.04%/1.46% Required throughput deficits. These measurements support a modest work reduction, not completion of the performance backlog.

## Step 5.3 recovery qualification

Branch `milestone-5-3`, framework **0.5.3**, qualifies the existing runtime without changing its API, policies or storage formats. The [actual process-interruption tests](../../test/test_recorded_multi_source_recovery.cpp) stop multi-input issuance, acknowledgment, release and close around operation-image commitment and installation. They cover Strict and RoundRobin with shared or distinct producer logs, repeat interrupted recovery, and distinguish committed processing from derived transport hints. Recycled descriptors do not replace protected log-backed heads; stale tokens cannot finish their redelivery.

The [connection-independence tests](../../test/test_recorded_multi_source_independence.cpp) keep unrelated established peers running while the affected multi-input Source is paused or its recovery is interrupted again, with the actual Session administrative gate held. The [public API tests](../../test/test_public_multi_source.cpp) exercise unequal per-input processing prefixes, consumer Task replacement, pending heads and acknowledgment-free replay after ring wrap. Credit is an absolute per-Queue position; replacement and old-message replay do not grant it a second time.

Step 5.3 added Source close and reopen after the first acknowledgment in [Lesson 19](../../examples/primer/19_source_selection.cpp), checking that Strict and RoundRobin resumed in the expected order. The primer distinguishes that Source restart from replacing its owning Task.

Further performance optimization is deferred while feature development resumes. This step uses focused regression checks rather than another broad benchmark campaign. The independence tests report actual cold replacement time after process termination, including selected-image repair. `PublicRuntimePerformance.ResumedMultiInputMessagingKeepsColdRecoveryWorkOutOfTheHotPath` separately reports Source reopening, retained-history catch-up and resumed same-process cycles. Across 1/2/4/8 inputs, both modes, both policies and both producer layouts, the resumed path must retain the existing zero-allocation, zero-native-metadata-work and zero-Session-gate control; Linux also intercepts direct PID calls. Timing is observational, with no speedup claim or wall-clock pass threshold. Existing latency/throughput reports remain historical evidence; policy changes in subsequent steps still require their scope-appropriate checks.

## Step 5.4 Fair selection

Branch `milestone-5-4`, framework **0.5.4**, enables `SelectionPolicy::Fair` and `selection = "fair"` in TOML. Once each input's readiness is resolved at its producer's fixed cut, a ranked traversal finds the first eligible input and remembers the first ready input. If every ready input has spent its quota, the first ready input wins in the next round. Replenishment changes the Source round and the selected input row. Its cost is independent of the number of idle or spent rows.

Required acknowledgment commits the debit, group cursor and pin together. The progress writer verifies the selected input's allowance using its retained owner state. A second readiness scan at commit would duplicate the selector's work and could observe a later producer cut. Recovery installs and validates the selected absolute state. None keeps its own budget and tie state locally. The [progress layout](../recorded-acknowledged-progress.md#source-progress-file-30) uses its existing format and reserved budget fields.

Public order and restart tests, native byte fixtures and actual process interruption cover the round boundary. [Lesson 19](../../examples/primer/19_source_selection.cpp) distinguishes Fair from both existing policies and checks that required-mode reopening preserves a partially spent quota.

The [Linux ARM64 study](../../benchmarks/results/milestone-5-fair-selection/REPORT.md) compares Strict and RoundRobin against staging 0.5.3 and reports Fair service shares, latency and verified throughput alongside the nanomsg transport control. The [macOS ARM64 guard report](../../benchmarks/results/milestone-5-fair-selection/MACOS-GUARDS.md) records same-process regression checks separately.

## Step 5.5 WeightedRandom selection

Branch `milestone-5-5`, framework **0.5.5**, enables `SelectionPolicy::WeightedRandom` and `selection = "weighted_random"`. The Source resolves every input at its acquired producer boundary, sums positive weights for ready inputs, then maps an unbiased SplitMix64 draw into the ready inputs in Queue-ID order. It keeps the direct single-input scan and skips the generator whenever fewer than two inputs are ready. The fixed membership and bounded priority range keep sums representable. The rejection loop has bounded expected cost.

An omitted seed is generated during registration and stored with the Source definition. The initial progress binding records that seed. Required acknowledgment commits the full post-draw state with the pin, and recovery finishes the same operation after an interruption. In None mode the state is local and restarts from the recorded seed. The tests exercise independent seed and bucket vectors, full-width seeds, stable registration retry, known ready sets, approximate service shares, replay and actual process interruption. [Lesson 19](../../examples/primer/19_source_selection.cpp) uses a fixed seed and known backlog to demonstrate the next choice after reopening.

The [Linux ARM64 study](../../benchmarks/results/milestone-5-weighted-selection/REPORT.md) measures the wider ready-set scan and selection under skew, checks existing policies against 0.5.4, and reports the nanomsg transport control. The [macOS ARM64 guards](../../benchmarks/results/milestone-5-weighted-selection/MACOS-GUARDS.md) use a separate same-process workload.

## Step 5.6 configured allowed loss

Branch `milestone-5-6`, framework **0.5.7**, implements `DeliveryPolicy::AllowLoss` / `delivery = "allow_loss"` with all four selection policies and either acknowledgment mode. Build 0.5.6 was assigned to the separate staging synchronization PR. Producers bypass only Queue-credit admission and retain every accepted log record; consumers use immutable records, finite freshness cuts and a shared 32-record probe budget for tail discovery and anchor positioning.

A committed gap records its exact range and protected resume anchor without charging scheduling. Notifications repeat after reopening until a later successful receive result settles them. Required-mode resolution and the conservative contiguous processing prefix remain distinct. None-mode loss floors survive reopening without adding a progress image to ordinary messages. Preallocated gap ledgers and reserved generation debt allow gap follow-up and terminal processing without new message-log capacity.

Native Session **5.0** / features **0x1f**, connection **5.0** and Source progress **3.0** reject earlier development resources before access. Producer-log header 3.0 and portable Publication encoding 1 remain unchanged. Create fresh Sessions. [Lesson 20](../../examples/primer/20_allowed_loss.cpp) and its TOML file demonstrate both acknowledgment modes, repeated gap notification and retained replay through public calls. Tests include malformed ledger/image checks, protected pins, mixed delivery policies, full logs, actual process interruption and repeated recovery.

Performance investigation and tuning run on the local macOS ARM64 and Linux ARM64 before final CI validation. The focused loss guard checks zero hot allocations/native metadata/Session-gate work and the shared 32-record probe bound. End-to-end qualification compares live and delayed-consumer cases with recover-from-log and pinned nanomsg controls; accepted, delivered and skipped populations remain separate. Reports, plots, provenance and archive checksums are kept in Git, with every raw attempt on the archive.

The [local qualification report](../../benchmarks/results/milestone-5-allowed-loss/REPORT.md) records the routing/credit refinements, latency and completed-message throughput, existing-policy regressions and scheduling limits. Its [restoration guide](../../benchmarks/results/milestone-5-allowed-loss/ARCHIVE.md) preserves initial, superseded, confirmation and final attempts separately.

## Step 5.7 public application and completion

Branch `milestone-5-7`, framework **0.5.8**, completes the multi-process example and the [milestone completion review](milestone-5-current-completion.md). Independent producer Tasks feed one consumer-owned Source through public calls. The example keeps selection, per-Queue FIFO, processing acknowledgment, explicit gaps, replacement and immutable replay distinct. Cross-product qualification exercises supported policy, acknowledgment, delivery and producer-layout combinations.

Step 5.7 kept the framework runtime and storage formats and qualified it with staging/candidate cost guards on the local Mac. The [completion review](milestone-5-current-completion.md) records the historical Linux deferral and the [0.5.7 long-run nanomsg comparison](../../benchmarks/results/milestone-5-matched-inputs/REPORT.md).

## Integration release

Framework **0.5.9** integrates Milestone 5 from `milestone-5` into `main`. The [completion review](milestone-5-current-completion.md) records the release qualification on macOS ARM64 and Linux ARM64 and the final CI requirements. Published requirements for Session admission follow the format versions described above.
