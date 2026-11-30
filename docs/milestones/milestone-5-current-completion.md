# Milestone 5 current completion review

**Review candidate: step 5.7, framework 0.5.8.** A **Source Queue Set** is one consumer's collection of input Queues. Milestone 5 implements choosing among those inputs while keeping each Queue's order, delivery progress and optional processing acknowledgment separate. This document describes the current runtime; the [milestone plan](milestone-5.md) retains the development sequence and historical versions.

The step-5.7 changes add the public multi-process lesson and qualification. The validation record below identifies the measured source, local results and CI evidence. A separate `milestone-5` → `main` PR receives its own next unused framework build number; this review does not claim that integration has already happened.

## Implemented profile

| Facility | Current contract |
| --- | --- |
| Inputs and ownership | One registered producer Task per Queue; one Source owner across all its inputs. Queues may share a producer Task/log or use distinct Tasks/logs. Session configuration bounds membership and storage. |
| Selection | Strict priority with round-robin ties, priority-independent RoundRobin, ranked Fair message budgets and WeightedRandom using positive priorities as weights. The [selection contract](../source-selection-contract.md) defines exact readiness, tie, budget and random-state rules. |
| Acknowledgments | Required mode has one Source-wide outstanding `Delivery` and token. Repeated receive returns that pin; acknowledgment certifies processing, while release/close leaves the head eligible for redelivery. None mode returns `MessageView` without a processing token. |
| Delivery policy | Recover-from-log is the default. AllowLoss may skip stale, unprotected delivery through explicit inclusive `DeliveryGap` ranges. A Source can mix both policies, with one acknowledgment mode for the Source. |
| Recording and replay | Every accepted message remains in its producer-owned log, including messages skipped for delivery. Public `LogArchive` captures finite committed cuts; a Queue filter preserves accepted order. No global order across independent producers or exact consumer execution order is invented. |
| Processing progress | Required progress is independent per input. A later ACK cannot turn a skipped range into a contiguous processed prefix. None cannot report a processing watermark. Transport credit is separate from both processing and retained log capacity. |
| Replacement | Required resumes committed scheduling/progress and protected heads. None resets local scheduling and may repeat messages; default reliable inputs replay from the beginning, while loss-enabled inputs retain their committed restart floors and protected anchors. |
| Critical path | Established messaging acquires no Session administrative gate. Ownership, per-producer serialization and per-Source serialization remain; the Session is used for setup/admission and administrative recovery. |
| Storage and waiting | Fixed preallocated native resources, bounded producer logs and Spin waiting. QueueFull and LogFull are distinct. Returning credit, acknowledging or declaring a gap reclaims no accepted log storage. |

Strict permits lower-priority starvation. Fair is ranked service with a message allowance, not cyclic service across every priority. WeightedRandom gives probabilities rather than a deterministic starvation bound. A recorded seed repeats choices only for the same readiness sets and operation history. See the [glossary](../glossary.md) and [public runtime](../public-runtime-admission.md) for terminology, supported schemas and ownership/lifetime details.

Current native admission is Session **5.0**, required features **0x1f**, synchronization revision **2**, connection **5.0** and Source progress **3.0**. Producer-log header **3.0** and portable Publication encoding **1** remain current. Earlier development Sessions are rejected before access; create fresh Sessions rather than applying an older layout to current bytes. Process interruption on a running coherent host is the failure scope. There is no synchronous disk-flush or power-loss recovery promise.

## Coverage audit

The suites below have different jobs. Public tests show application calls; private byte/counter fixtures and actual process termination test the underlying protocol. They are not interchangeable evidence.

| Requirement | Evidence and scope |
| --- | --- |
| All selection/delivery/acknowledgment combinations | [Public Source qualification](../../test/test_public_source_qualification.cpp) has 24 named policy/mode/delivery rows. Their 160 topology scenarios cover all four policies, both acknowledgment modes, reliable/loss/mixed inputs, 1/2/4/8 Queues and shared/distinct producer Tasks/logs. A one-input mixed case is impossible and the equivalent one-input layout is not duplicated. |
| FIFO, identity, gaps and processing | That matrix checks exact per-input Queue sequences, publication identities, payloads, visible gap coverage, replay floors, independent conservative processing prefixes and the absence of extra results. A Queue with a skipped prefix never gains certification from later ACKs. |
| Replacement and pins across the matrix | The first unacknowledged message or gap is followed by Source close and owning-Task replacement. Old tokens reject; unsettled gaps repeat. A later replacement checks Required completion versus None replay/floors. Repeated Required receive retains the same global pin. Owning message copies retain their header/payload. |
| Credit and capacity | The matrix fills reliable windows, observes rejection without a Queue sequence, drains/reopens and accepts the next sequence. Its additional four Fair/WeightedRandom shared/distinct scenarios verify that replaying wrapped reliable history cannot free a newer message's only slot. Existing [public admission](../../test/test_public_runtime_admission.cpp) and [allowed-loss examples](../../test/test_public_allowed_loss.cpp) separately cover full producer logs, unchanged rejection and processing/gap settlement at exhaustion. |
| Exact scheduling behavior | [Public multi-input tests](../../test/test_public_multi_source.cpp) check RoundRobin priority independence, Strict preemption/tie rotation, Fair quotas and replenishment, and specified weighted draws/rejection arithmetic. They cover empty/rejoining inputs, unknown readiness at finite cuts, required scheduling continuity and None reset behavior. The qualification matrix deliberately does not duplicate the selector implementation as a second model. |
| Loss/replay interaction | [Public allowed-loss tests](../../test/test_public_allowed_loss.cpp) retain every accepted record in public replay, protect issued/released heads and gap anchors, replace pending notifications across inputs, and verify that a gap spends neither a Fair message budget nor a committed random draw. |
| Actual interruption and repeated recovery | [Multi-input process recovery](../../test/test_recorded_multi_source_recovery.cpp), [loss process recovery](../../test/test_recorded_loss_recovery.cpp) and [loss progress fixtures](../../test/test_recorded_loss_progress.cpp) stop operations around commitment/installation, repeat interrupted repair, reject stale tokens and repair input hints. Private malformed-image/ledger/counter fixtures are explicitly identified as such. These targeted histories do not claim to enumerate every possible interleaving. |
| Connection independence | [Multi-input independence tests](../../test/test_recorded_multi_source_independence.cpp) hold the actual Session gate while a paused/interrupted affected Source coexists with established unrelated messaging. This qualifies the ownership boundary, not immunity to shared CPU/cache/storage pressure. |
| Cost limits | Existing [public performance guards](../../test/test_public_runtime_performance.cpp) cover all four policies, both modes, 1/2/4/8 inputs, both log layouts and resumed messaging. They check hot allocations, direct Linux PID calls, administrative/native resource work and cold-versus-warm work. The loss guard separately checks the aggregate 32-record probe bound and zero hot resource work. These same-process checks are not IPC latency or throughput benchmarks. |

The matrix uses actual public APIs and registered producer roles within one test process. The public multi-process lesson and its coordinator supply independent-executable coverage; the process-death suites supply controlled termination coverage. Neither is inferred merely from using several Task IDs.

## Programmer path

[Primer lesson 19](../../examples/primer/19_source_selection.cpp) introduces the four selectors and restart behavior. [Lesson 20](../../examples/primer/20_allowed_loss.cpp) explains gaps, protected anchors, both acknowledgment modes and retained replay. The [primer](../primer.md) and extended [native pipeline lesson](../../examples/primer/17_native_pipeline.cpp) provide the public multi-process walkthrough. The compiled sources remain canonical; configurations are explicit TOML, and fallible public calls are checked.

The completion application uses several independent producers and one Source consumer. It does not require the milestone-6 Publishing Queue Set engine or present that planned fan-out API as operational. Its smoke coordinator checks the configured policy, per-input order/progress, gaps, replacement and retained replay. Exact current commands and expected outcomes belong in the primer beside the runnable examples.

## Performance evidence and remaining work

Linux latency and verified completed-message throughput remain the primary targets. Each report preserves its own source, host, workload, denominator, unfavorable attempts and raw-restoration route. Historical measurements are not silently relabeled as a new full-matrix measurement of 0.5.8.

| Evidence | What it establishes and what it does not |
| --- | --- |
| [Initial Source study](../../benchmarks/results/milestone-5-source-selection/README.md) | Historical multi-input introduction, same-host controls and selection workload. Later features and runtime revisions retain their own qualification. |
| [Fair](../../benchmarks/results/milestone-5-fair-selection/REPORT.md) and [WeightedRandom](../../benchmarks/results/milestone-5-weighted-selection/REPORT.md) | Policy-specific completed throughput, per-input latency/service behavior and controls. Their Mac guard reports separate same-process cost from process-pair latency. |
| [Allowed-loss qualification](../../benchmarks/results/milestone-5-allowed-loss/REPORT.md) | Live and delayed-consumer acceptance/delivery/loss populations, routing/completion tuning and same-host recover-from-log controls. The historical nanomsg two-tag workload uses one connection and doubles total work; it is not a matched independent-input scaling result. |
| [Fixed-total matched inputs](../../benchmarks/results/milestone-5-matched-inputs/REPORT.md) | One versus two real connections with the same total message count on the local Mac and `neo`. Its 0.5.7 runtime is unchanged by the benchmark follow-up. It does not isolate selector overhead from buffering, log traversal and differing recording/acknowledgment contracts. |

The latest fixed-total study finds lower Angaria throughput with a second input on both hosts. Angaria None still exceeds nanomsg's completed throughput on `neo`, while nanomsg has lower latency; nanomsg leads both measures on Mac. Those are workload/host-specific results, not a universal ranking. In particular, saturated credit windows contribute queueing latency and are not an unloaded single-message latency measurement.

The allowed-loss study also retains a repeatable short-burst Mac None latency regression and Linux latency concerns. The later, longer matched-input study has no matched staging-runtime control and cannot establish that those earlier regressions were fixed. Their prior investigation and retained evidence remain relevant. Additional performance tuning can be reviewed separately without rewriting the recorded comparisons or treating functional completion as a speedup.

Remaining performance investigations include multi-input/shared-log traversal, policy/readiness costs and per-input tails under skew, credit-window queueing, and idle Spin CPU. Waiting changes belong to milestone 7; log growth/rotation belongs to milestone 8. A significant new repeatable regression in step 5.7 must still be investigated or explicitly accepted with evidence before integration.

**Step-5.7 validation record:**

- New public qualification: strict local Release standalone **25/25 tests passed**, including 160 main topology scenarios and four additional replay-credit scenarios. This is the focused development result, not a predeclared final-CI outcome.
- Frozen implementation: `8182fbee6e26d050167abbfa2e44e365e738f1b7`, compared with merged staging `d7a84cb93363eae3a5e09216c0bf54e04393d606`. The runtime and public-header trees are identical; generated framework-version metadata changes from 0.5.7 to 0.5.8.
- Strict local Mac Release (`-Wall -Wextra -Werror`, diagnostics enabled): **1,143/1,143** full-suite entries passed. The subsequently registered completion-evidence schema CTest also passed, checking nine parser cases. The public fan-in walkthrough passes all **21** scenarios.
- The [completion cost report](../../benchmarks/results/milestone-5-completion/REPORT.md) retains the three initial Mac pairs and three separately declared confirmation pairs. Every deterministic guard passes. Clock observations are mixed, with higher None/history cycle medians retained as unresolved observations. These are same-process diagnostics, not new IPC latency/throughput measurements or a speedup claim.
- A new `neo` run was explicitly deferred for this step after connectivity was unavailable. No new Linux performance result is claimed. The [fixed-total IPC study](../../benchmarks/results/milestone-5-matched-inputs/REPORT.md) remains the latest Mac/Linux comparison, with the same runtime/header source trees and its original version, workloads and limitations.
- Implementation-head CI passes [Linux x86_64 and the matched adapter smoke](https://github.com/smangano/angaria/actions/runs/46411096303), plus [Linux ARM64 and macOS ARM64](https://github.com/smangano/angaria/actions/runs/46411096189). Final report-head CI is recorded in [step PR 84's checks](https://github.com/smangano/angaria/pull/84/checks). macOS x86_64 remains request-only.
- New raw guard observations, source/build provenance, all preflights and confirmation attempts follow the [completion archive catalog and restoration guide](../../benchmarks/results/milestone-5-completion/ARCHIVE.md). Historical archives remain intact. Compact summaries do not substitute for restoring and reconstructing the raw evidence.

## Features still assigned to later work

| Capability | Placement and current limit |
| --- | --- |
| Publishing Queue Set execution | Milestone 6: one recorded publication to a destination set, all-destination acceptance by default, configurable partial delivery, retry and independent destination progress. Current metadata/declarations are not a working fan-out engine. The five-process demonstration belongs there. |
| Alternative waiting/notification | Milestone 7: sleeping/notification resources, wakeup races, replacement and platform coverage. Spin is current; idle CPU is a known tradeoff. |
| Storage growth, rotation and reclamation | Milestone 8: discoverable segments, capacity/retention boundaries and safe lifetime protection for replay, borrowed data and pending processing. Current fixed logs eventually return LogFull. Finite successful benchmarks do not prove indefinite operation. |
| Remaining Fields, pools and serialization | Milestone 9: complete the remaining schema/Field/pool and payload-format coverage. Existing supported Binary schemas retain their current limits. |
| Generalized inspection, replay bundles and traces | Milestone 10: complete tooling, portable catalog/progress bundles, converters and optional execution tracing. Current message replay preserves accepted records, not an exact consumer execution schedule. |
| Live topology mutation | The current Registry is sealed at messaging admission. Reserved capacity does not authorize runtime registration or membership edits; those require a separately reviewed lifecycle protocol. |

The supported-profile table, roadmap, public API documentation, TOML examples and primer were reviewed together. Review the validation record, performance tradeoffs and raw evidence before opening the separate milestone integration PR. Approval and passing CI on that integration head remain separate from completing step 5.7.
