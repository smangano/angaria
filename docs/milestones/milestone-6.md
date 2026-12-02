# Milestone 6 Publishing Queue Sets

Milestone 5 reached `main` through [PR #85](https://github.com/smangano/angaria/pull/85) at **0.5.9**. Staging branch `milestone-6` starts at that merge, `ccc2a33125bdf0739583e51214f19d5e0b53b47a`. Step **6.1**, framework **0.6.1**, defines the [Publishing contract](../publishing-contract.md) and the review sequence below.

## Review sequence

Each step PR targets `milestone-6`. The completion PR targets `main` and receives the next unused version under the [versioning policy](../../ROADMAP.md#versioning).

| Step | Branch | Scope and exit evidence |
| --- | --- | --- |
| 6.1 | `milestone-6-1` | Review ownership, acceptance, explicit retry, committed-tail recovery and replay. Specify format, capacity, application and performance gates before enabling a new path. |
| 6.2 | `milestone-6-2` | Implement private multi-destination append, index rebuild and routing for initial all-destination acceptance. Add independent byte fixtures and scoped encode/commit/lookup/reopen cost checks. Review native layout admission and retain the direct-path controls. |
| 6.3 | `milestone-6-3` | Admit public all-destination Publishing in programmatic and TOML Sessions. Test real full credit, byte/count exhaustion, stable ID outcomes and independent Source progress. Add a public primer example and the full native fan-out performance matrix. |
| 6.4 | `milestone-6-4` | Admit partial acceptance and cumulative outcome lookup for initial publish. Test mixed, all-eligible and all-rejected sets, including recover-from-log and AllowLoss destinations. Compare complete and partial populations with same-policy controls. |
| 6.5 | `milestone-6-5` | Implement explicit retry, retained payload resolution and Queue replay in acceptance order. Test older IDs, replacement, no-op retries and replay cuts before and after a retry. Measure new credit and retry work, fixed-capacity behavior and end-to-end delivered throughput. |
| 6.6 | `milestone-6-6` | Qualify actual process interruption, repeated recovery, partial hint installation, mixed Source profiles and independence. Compare reopen and catch-up with the matching uninterrupted workload. |
| 6.7 | `milestone-6-7` | Complete the five-process trading simulation, primer and milestone review. Run the final native qualification on Mac Studio and Neo. Retain same-host controls, complete raw evidence, and passing Linux x86_64, Linux ARM64 and macOS ARM64 CI on the final integration head. macOS x86_64 is request-only. |

Framework **0.6.2** implements the [private Publishing profile](../producer-log.md#private-publishing-profile) for prepared all-destination appends and Source routing. The [component report](../../benchmarks/results/milestone-6-private-publishing/REPORT.md) records Mac Studio and Neo cost checks, including the confirmed Neo direct cold-reopen increase. Framework **0.6.3** admits public all-destination Publishing with the same producer-log feature. [Lesson 21](../primer.md#21-publish-one-message-to-two-independent-consumers) shows two independent consumers and how one full Queue stops both routes before any acceptance. The [public comparison](../../benchmarks/results/milestone-6-public-publishing/REPORT.md) records the full fan-out matrix and same-host direct controls.

Framework **0.6.4** admits partial acceptance for initial Publishing. The producer stores accepted and rejected rows together and advances only the accepting Queue sequences. The same lesson shows how to look up the original result after credit returns. The [qualification report](../../benchmarks/results/milestone-6-partial-publishing/REPORT.md) records complete, mixed and all-rejected runs, along with the same-host controls.

Framework **0.6.5** lets a producer retry selected destinations of a retained partial publication. [Lesson 21](../primer.md#21-publish-one-message-to-two-independent-consumers) demonstrates how returning Audit Queue credit lets the original event reach Audit with the same publication ID. Archive cuts preserve the outcome at capture time, and Queue replay follows each Queue's acceptance order. The [retry qualification](../../benchmarks/results/milestone-6-publishing-retry/REPORT.md) measures retry, producer replacement and existing-path controls.

Framework **0.6.6** qualifies initial publication and retry around the producer's committed-tail store and partial hint installation. Real-process tests verify replacement, live credit return, ring reuse and independent progress. The [recovery qualification](../../benchmarks/results/milestone-6-publishing-recovery/REPORT.md) compares replacement and uninterrupted delivery with the same accepted workload and records the existing-path fan-out controls.

Framework **0.6.7** adds the [runnable five-process simulation](../primer.md#22-run-a-five-process-trading-simulation), the [completion review](milestone-6-completion.md) and [final native qualification](../../benchmarks/results/milestone-6-final-qualification/REPORT.md).

Framework **0.6.8** integrates the completed Publishing profile into `main`. The [integration qualification](../../benchmarks/results/milestone-6-integration/REPORT.md) compares it with merged staging on Mac Studio and Neo.

## Correctness and recovery gates

- Start the public tests from a Session with one producer and independently owned consumer Sources. Verify one immutable payload and publication identity, exact per-Queue sequence and delivery metadata, and cumulative outcomes in the original destination order. Mix direct sends and sets sharing a Queue. Exercise name and ID lookups, claim ownership and output buffers smaller than the full snapshot.
- Force true backpressure by filling a recover-from-log Queue with one credit while a peer Queue has available credit. All-destination rejection preserves the committed tail, both Queue counters and the ready peer's empty receive. Repeat after credit returns. Fill byte and record quotas independently. Exercise partial acceptance with every, some or zero eligible destinations and confirm independent credit and Required acknowledgment or None delivery.
- Retry an explicit subset of previously rejected routes of an earlier publication after other IDs have been accepted. Verify the unchanged original payload and publication time, new per-Queue sequences and enqueue times, same-ID `publish` behavior and repeated retry without duplicate acceptance. Test mixed accepted and still-rejected requests, invalid subsets and a replacement publisher. A frozen pre-retry cut keeps its earlier outcome. A Queue-filtered cut preserves acceptance order when a retry accepts an older ID.
- Terminate a real publisher while writing a provisional record, after the complete record and before the tail store, after the store and before the first ring hint, and between hints. Apply the same boundaries to retry records. Exercise a live pause after commit, late hints after credit return, ring wraparound and interruption during replacement. Verify that an unrelated producer can continue messaging throughout. Block forged snapshot references and malformed record boundaries before exposing delivery or archives.

Use existing [producer codec fixtures](../../test/test_producer_log_format.cpp), [process restart harness](../../test/test_recorded_queue_restart.cpp) and [public cost guards](../../test/test_public_runtime_performance.cpp) where they express these guarantees. Keep the expected wire bytes and public outcomes independent of the implementation. The deterministic admission, visibility and sequence assertions run in ordinary CI. Hosted timing has no wall-clock acceptance threshold.

## Performance qualification

Linux latency and verified completed-publication throughput are primary. Run native measurements on Neo and Mac Studio before final CI. Compare revisions within a host. Use [same-host prior direct-send controls](../../benchmarks/results/milestone-5-integration/REPORT.md), including the single-input 64-credit Required p99 case, which exposed stalls at receipt-ledger boundaries on both platforms. Measure singleton overhead, sustained fan-out and the slowest required destination separately. The design step makes no timing claim.

The initial public fan-out comparison uses one producer process and **1, 2, 4 or 8 independent consumer processes**. Run **64, 256 and 1,024 byte** identical checked payloads, including the common benchmark identity envelope. Use a fresh Session, an 8,192-publication drained preload, 4,096 warmup publications and 16,384 measured logical publications. Angaria uses eight logical credits per reliable destination. Record nanomsg's requested and actual byte buffers. Balance all six profile orders for native Required, native None and pinned classic nanomsg 1.3.0, for **216 attempts per host**. The [IPC plan](../nanomsg-comparison-plan.md) supplies the shared monotonic clock checks, start and finish barriers and payload verification. Pin or record scheduling and placement within each host.

For nanomsg, use one IPC PUSH/PULL pair per destination. Give every copy the same logical publication ID and timestamp, with the same declared destination order. A logical publication counts as complete when every expected destination verifies its delivery. Report verified logical publications/s, delivery p50/p99 per destination and latency to the last required consumer. Report the rate and latency through the last processing acknowledgment for Required separately. Include producer call time, acceptance counts, credit pressure, reserved/committed bytes and CPU. Nanomsg supplies neither the single atomic acceptance decision nor a retained payload or processing acknowledgment. Any repeated-direct-send Angaria control belongs to a separate application-level cohort with one library ID and log record per Queue.

Use separate cases at four destinations with one credit and with a 20 ms pause on one consumer before logical publication 4,096. For partial acceptance and retry, retain accepted, rejected, retried, delivered, acknowledged and skipped populations independently. Completion uses the declared required recipient set and only verified deliveries or completed acknowledgment, as applicable. A skipped delivery remains visible as a gap. Measure archive capture and catch-up separately from warm sends. Record the expected direction for each implementation PR. Native fan-out should retain one payload copy in the producer log and incur per-destination eligibility and result work. Short histories and singleton direct sends remain regression controls. Store compact reports and provenance in Git, preserve every raw attempt and verify the durable archive copy before publication. [Archive policy](../../benchmarks/results/README.md)

## Five-process simulation

[Lesson 22](../primer.md#22-run-a-five-process-trading-simulation) runs the public implementation with the common TOML loader. The earlier [trading API example](../../examples/trading_api.cpp) is a compile-only proposal. The [native pipeline lesson](../../examples/primer/17_native_pipeline.cpp) introduces the worker/coordinator pattern used by the five-process program.

| Process | Inputs and outputs |
| --- | --- |
| Market-data feed | Publishes deterministic quotes to Strategy and Risk through separate Queues. The quote paths can use configured allowed loss. |
| Strategy | Consumes quotes and execution reports. Publishes simulated orders to Risk and Audit. |
| Risk gateway | Receives orders and applicable quotes, emits decisions to Audit and sends approved orders to Exchange. |
| Exchange simulator | Receives approved orders and publishes execution reports to Strategy and Audit. |
| Audit consumer | Reads its own order, decision and execution-report Queues and checks them against the expected application trace. |

Qualify default all-destination acceptance and configured partial acceptance with explicit retry. Use recover-from-log and independent acknowledgment on the order, risk-decision and execution-report paths. Create a genuine credit-full branch, exercise ring wraparound and bounded log exhaustion, and terminate and restart publishers and consumers in declared scenarios. Verify exact payloads, per-Queue order, progress and visible gaps. Keep stable application order and execution IDs so replay or redelivery does not create duplicate simulated effects. The process harness checks the application trace and declared bounds. It does not assume any total order across independent producers.

Extend the primer as each public call lands. Keep the current metadata lesson and use a separate runnable Publishing lesson when execution is available. The final lesson can then use the full simulation with explicit TOML, options, error checks and documented restart commands.
