# Milestone 6 completion review

Step 6.7, framework **0.6.7**, completes the Publishing Queue Set profile and adds the five-process trading simulation. The [milestone plan](milestone-6.md) records each step. The staging-to-`main` integration has its own version and qualified PR head. [Versioning policy](../../ROADMAP.md#versioning)

## Supported Publishing profile

| Facility | Contract |
| --- | --- |
| Topology | A sealed Publishing Queue Set has an ordered list of Queues owned by one producer Task. Each Queue belongs to one consumer's Source and tracks its own sequence and progress. TOML and programmatic configuration use the same runtime admission. |
| Acceptance | All-destination acceptance requires room on every reliable route. Partial commits for eligible destinations and reports a known rejection on each full route. AllowLoss accepts without reliable credit and keeps committed payloads available for replay. |
| Explicit retry | A retained Partial publication can accept additional named destinations. It keeps its original publication ID, payload and publication time. Lookup reports cumulative outcomes in the original destination order. |
| Interruption | One producer-log tail update commits the accepted routes. Consumers can recover them with missing or partially installed descriptor hints. Producer replacement validates the committed prefix and restores the outcomes. |
| Replay | A producer or schema cut returns an original once with the outcomes at that cut. A Queue cut returns the records in that Queue's acceptance order, including retries of older publications. |
| Bounds | Each producer log has fixed byte and record reservations. A successful initial publish and a retry that accepts new routes each consume one record slot. Credit and acknowledgment leave accepted records available for replay. |

Native messaging uses the format and feature profiles in the [Publishing contract](../publishing-contract.md) and [producer log format](../producer-log-format.md). Recovery covers interruption of processes on a running coherent host. The current Source waiting policy is Spin.

## Verification

| Requirement | Evidence |
| --- | --- |
| Real credit pressure, ordered outcomes and capacity | [Public Publishing tests](../../test/test_public_publishing.cpp) fill Queues, distinguish byte and record bounds, and check retained IDs, explicit retry and frozen replay. |
| Actual process death and replacement | [Publishing restart tests](../../test/test_recorded_publishing_restart.cpp) stop publishers at six boundaries from provisional writes through partial hints. [Live pause tests](../../test/test_recorded_publishing_live.cpp) return credit, wrap rings, and verify an unrelated producer can continue. |
| Committed record validation | [Record validation tests](../../test/test_publishing_record_validation.cpp) deliberately damage native data and check that live delivery, writer replacement and fresh replay reject it. |
| Public multi-process application | [Lesson 22](../primer.md#22-run-a-five-process-trading-simulation) qualifies All/Strict/reliable and Partial/Fair/loss configurations. The coordinator asserts per-Queue sequences, stable application IDs, exact gaps, audit deduplication, and bounded producer-log exhaustion. |
| Performance | The [final native report](../../benchmarks/results/milestone-6-final-qualification/REPORT.md) compares completed delivery throughput, tail latency and recovery on Mac Studio and Neo. The [archive guide](../../benchmarks/results/milestone-6-final-qualification/ARCHIVE.md) links the raw inputs and reconstruction commands. |

The integration gate uses Linux x86_64, Linux ARM64 and macOS ARM64 on the integration PR's final head. macOS x86_64 qualification is available on request.
