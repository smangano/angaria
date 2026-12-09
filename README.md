# Angaria

> **Development status:** Angaria is under active development and is incomplete. Its design, APIs, configuration, and persisted data formats may change incompatibly before the stable **1.0.0** release.

<p align="center">
  <a href="assets/logos/README.md"><img src="assets/logos/A1_original_web.png" alt="Angaria — C++ messaging library" width="360"></a>
</p>

Angaria is a C++ inter-process messaging framework for bounded cooperating processes on one machine. It provides a shared Registry, producer-owned message logs, consumer-owned Source Queue Sets and producer-owned Publishing Queue Sets. A Source can select among several inputs using Strict, Fair, RoundRobin or WeightedRandom. A Publishing Queue Set lets a producer publish one message to several destination Queues, with all-destination acceptance or partial acceptance and explicit retry. The [roadmap](ROADMAP.md) traces these features to the [original design wiki](https://github.com/smangano/angaria/wiki/Angaria).

Framework **0.9.9** integrates Milestone 9. The [completion review](docs/milestones/milestone-9-completion.md) links the runnable message-format lessons and the macOS ARM64 and Linux ARM64 results.

Framework **0.9.3** adds [fixed Binary arrays, tuples, and repeating groups](docs/compound-fields.md). [Lesson 34](docs/primer.md#34-combine-arrays-tuples-and-repeating-groups) shows nested Fields and bounded rows.

Framework **0.9.2** adds [Binary scalar formats](docs/scalar-formats.md) for wide bit masks, calendar and time values, durations, sequence numbers, and GUIDs. [Lesson 33](docs/primer.md#33-encode-dates-times-and-other-fixed-width-scalars) demonstrates their TOML setup and C++ round trip.

Framework **0.9.1** adds [FIX TagValue and SBE labels](docs/labeled-payloads.md) for pre-encoded bounded bytes. [Lesson 32](docs/primer.md#32-carry-fix-tagvalue-and-sbe-bytes) sends and replays both formats through their exact schemas.

Framework **0.8.7** is the Milestone 8 integration release. The [completion review](docs/milestones/milestone-8-completion.md) describes how to combine recorded orders and ephemeral telemetry and links the macOS ARM64 and Linux ARM64 evidence. [Lesson 31](docs/primer.md#31-choose-a-queue-for-orders-and-telemetry) demonstrates both Queue profiles in one Session.

Framework **0.8.5** adds [explicit reclamation of consumed recorded history](docs/producer-log.md#recorded-retention-and-reclamation) for an eligible disk-limited producer. Framework **0.8.4** adds [disk-limited recording with a bounded runtime working set](docs/producer-log.md#disk-limited-recording). Framework **0.8.3** adds [bounded, on-demand segments for recorded producer logs](docs/producer-log.md#on-demand-producer-segments). Framework **0.8.2** adds [fileless ephemeral Queues](docs/ephemeral-queue.md). Framework **0.8.1** starts Milestone 8 with per-Task recorded producer budgets and a capacity query. Separate producer Tasks can keep order and telemetry logs independently bounded. [Producer capacity lesson](docs/primer.md#26-give-orders-and-telemetry-separate-producer-budgets) · [Budget settings](docs/configuration.md#tasks)

Framework **0.7.8** integrates Milestone 7. Recorded messaging accepts [bounded byte payloads](docs/bounded-byte-payloads.md) through direct Queues and Publishing. Sources support cancelable receive, and reliable direct writers support cancelable waits for Queue credit. The [completion review](docs/milestones/milestone-7-completion.md) records the supported profiles and links to the measurements.

Framework **0.6.8** is the Milestone 6 integration version. The [completion review](docs/milestones/milestone-6-completion.md) describes the supported profile, and the [integration benchmark report](benchmarks/results/milestone-6-integration/REPORT.md) records the macOS ARM64 and Linux ARM64 checks. Start with the [two-consumer Publishing lesson](docs/primer.md#21-publish-one-message-to-two-independent-consumers), then run the [five-process trading simulation](docs/primer.md#22-run-a-five-process-trading-simulation).

Framework **0.5.9** is the Milestone 5 integration release. The [completion review](docs/milestones/milestone-5-current-completion.md) describes the supported profile and its qualification. The [market-monitor example](examples/primer/17_native_pipeline.cpp) runs independent producers into one Source and demonstrates selection, consumer replacement, exact delivery gaps and retained replay. All four policies support required or no acknowledgments and recover-from-log or allowed-loss delivery.

Framework **0.6.1** starts Milestone 6 with the [Publishing Queue Set design](docs/publishing-contract.md) and [review plan](docs/milestones/milestone-6.md). The first step specifies fan-out acceptance, explicit retry, recovery and replay before implementation.

Framework **0.6.2** implements [private multi-destination append and routing](docs/producer-log.md#private-publishing-profile). Framework **0.6.3** admits public all-destination Publishing in programmatic and TOML Sessions. Framework **0.6.4** adds partial acceptance and ordered lookup for mixed outcomes. [Lesson 21](docs/primer.md#21-publish-one-message-to-two-independent-consumers) compares what each policy does when one Queue fills.

Framework **0.6.5** adds explicit retry for destinations rejected by Partial Publishing, and **0.6.6** qualifies producer interruption and replacement. Framework **0.6.7** adds the [five-process trading simulation](docs/primer.md#22-run-a-five-process-trading-simulation) and its [Milestone 6 qualification](docs/milestones/milestone-6-completion.md).

Framework **0.4.39** admits the independent messaging runtime through the public API. Applications can register their Tasks, schemas and connections, then send through `QueueWriter` and receive through a `SourceQueueSet` with one Active input at that release. Step 5.2 extends it to multiple inputs. Acknowledgment is enabled by default; TOML can select recorded unacknowledged delivery. Both modes retain every accepted message for inspection and replay. Established messaging uses producer/connection/consumer state without the Session administrative gate. See the [public runtime contract](docs/public-runtime-admission.md) and [latency and throughput qualification](docs/public-runtime-performance.md).

Framework **0.4.40** [reduces ownership-check overhead](docs/performance-fork-aware-ownership.md) using the existing fork-invalidation registry. Process/Thread ownership and early inherited-handle rejection remain part of the public runtime contract.

Framework **0.4.41** updates the [current milestone-4 completion review](docs/milestones/milestone-4-current-completion.md) and the [milestone-5 Source Queue Set plan](docs/milestones/milestone-5.md). Step 4.40 supplies the final current-runtime qualification below. At that review, multiple-input selection and configured stale-message loss were still planned; it changed no runtime behavior.

Framework **0.4.42** completes the [final qualification study](docs/milestone-4-final-qualification.md): **1,200 retained attempts**, with [latency and throughput plots](benchmarks/results/milestone-4-final-qualification/README.md). A separately labeled ordinary-send workload avoids unconditional acceptance lookup; the historical workload and both acknowledgment modes remain available. Linux throughput improves across matched payload controls, with documented latency and macOS ARM64 tradeoffs. Raw measurements are verified in the maintainer archive outside Git.

Framework **0.4.43** integrated Milestone 4. Its [completion review](docs/milestones/milestone-4-current-completion.md) records the supported behavior and qualification that preceded the [seven-step Milestone 5 sequence](docs/milestones/milestone-5.md).

Framework **0.5.1** begins milestone 5 with the [multi-input Source contract](docs/source-selection-contract.md). It defines plain round-robin and priority/fair/random selection, consumer-owned progress and future loss behavior for review. That review changed no runnable behavior; the following 0.5.2 implementation enables its first profile with fresh format-4 Sessions.

Framework **0.5.2** introduced bounded multi-input Source Queue Sets with plain `round_robin` and default `strict` selection. One Source owns scheduling and a single acknowledged Delivery. Each Queue retains independent FIFO and progress even when producer logs are shared. The [723-attempt qualification](benchmarks/results/milestone-5-source-selection/REPORT.md) records latency and throughput, including acknowledged-mode regressions and shared-log scaling limits. A [919-attempt optimization follow-up](benchmarks/results/milestone-5-source-hot-path/REPORT.md) improved Linux acknowledged throughput by 7.1%/6.9%/3.7% at 64/256/1,024 bytes against the prior PR head, with lower median latency and explicit p99/Mac tradeoffs. A separate matched milestone-4 control retained the remaining regression.

A further [reader/progress qualification](benchmarks/results/milestone-5-reader-progress/REPORT.md) retains 727 attempts and measures both approved internal optimizations against the preceding optimized head. Linux acknowledged throughput improves **9.2%/5.8%/3.9%** at 64/256/1,024 bytes, with lower median delivery latency in all six pairs per payload. Unacknowledged throughput changes are small and mixed. The independent milestone-4 control still shows a **6.5%/5.1%/3.5%** acknowledged throughput deficit; macOS ARM64 throughput and tail-latency regressions remain explicit. [Raw evidence and restoration](benchmarks/results/milestone-5-reader-progress/ARCHIVE.md) are retained separately from compact repository outputs.

The subsequent [receipt-cache qualification](benchmarks/results/milestone-5-receipt-cache/REPORT.md) keeps the full live 64-byte integrity comparison while reusing validated Source pin fields. Against the preceding optimized head, Linux acknowledged throughput improves only **0.80%/0.42%/0.56%**, and unacknowledged throughput falls **0.67%/0.58%/0.87%**. Its independent milestone-4 control retains **2.85%/3.04%/1.46%** acknowledged throughput deficits. These are separate matched populations; do not subtract changes across studies or hosts. macOS ARM64 results remain mixed, including a **5.34%** acknowledged 1-KiB throughput regression. The report and [archive guide](benchmarks/results/milestone-5-receipt-cache/ARCHIVE.md) preserve every screening, superseded and interrupted attempt alongside the final comparisons.

Framework **0.5.3** adds [multi-input recovery qualification](docs/milestones/milestone-5.md#step-53-recovery-qualification): actual interrupted issuance, acknowledgment, release and close; per-input credit repair; consumer replacement; and unrelated connection progress during recovery. [Lesson 19](examples/primer/19_source_selection.cpp) now reopens its Source during the receiving loop. This step changes no runtime API or storage format. Further optimization is deferred while feature development resumes.

Framework **0.5.4** adds [Fair selection](docs/milestones/milestone-5.md#step-54-fair-selection). Each input's priority sets its rank and message allowance per round. The primer demonstrates that a required-mode Source retains its remaining Fair allowance on reopen.

Framework **0.5.5** adds [WeightedRandom selection](docs/milestones/milestone-5.md#step-55-weightedrandom-selection). Priority weights choices among the ready inputs. Required acknowledgment preserves the committed random state on reopen. The primer demonstrates this with a fixed seed and a known backlog.

Framework **0.5.7**, step **5.6**, supports configured `allow_loss` delivery alongside default `recover_from_log`. Consumers report exact `DeliveryGap` ranges and protect their resume message; skipping never certifies processing or removes accepted log records. [Lesson 20](examples/primer/20_allowed_loss.cpp) demonstrates gaps, reopening and retained replay. Use fresh format-5 Sessions.

All registration and activation must finish before the first writer, Source, Publishing set or publication-ID issuer opens the runtime. That first admission seals the catalog. Use fresh development Sessions with native format **5.13**, required-feature mask **0xff** and synchronization revision **2**. The producer log declares the capabilities required by the sealed schemas and topology. Pinned source and measurements for earlier runtime profiles remain in Git history.

The current profile supports multiple outgoing Queues and exact or bounded-byte schemas per producer Task, Process and Thread Tasks, optional acknowledgment, explicit retry of retained Partial publications, replacement, backlog recovery, owning Message copies and public log replay/export. Framework **0.7.6** qualifies [cancelable receive and bounded direct-writer waits](docs/endpoint-waits.md) together with Spin and Linux `eventfd`. [Supported profiles](docs/milestones/milestone-7-native-qualification.md) · [macOS ARM64 and Linux ARM64 results](benchmarks/results/milestone-7-native-qualification/REPORT.md)

Framework **0.9.4** adds [Symbol and UTF-8 string Fields](docs/text-pools.md). Fixed Binary payloads carry compact references to text interned for the life of the Session. [Primer lesson 35](docs/primer.md#35-share-text-with-symbols-and-utf-8-strings) runs the complete example.

Framework **0.9.5** adds [optional Field constraints and units](docs/field-operations.md), along with checked bit-mask operations. Use [primer lesson 36](docs/primer.md#36-check-field-values-against-a-schema) for a working example.

Framework **0.9.6** adds [JSON, XML, CSV and plain-text serialization](docs/serialization.md) for scalar and compound Fields. [Primer lesson 37](docs/primer.md#37-serialize-the-same-values-in-four-text-formats) shows how to round-trip an ordered message.

Framework **0.10.1** adds [operator inspection](docs/operator-inspection.md). Use `angaria_inspect --session DIRECTORY` to see the configured topology and Queue bounds, recording profiles, and native Task ownership.

Framework **0.10.3** adds [configuration tools](docs/configuration-tools.md). Validate TOML with `angaria_config validate` and convert JSON, XML, or YAML using the Python converter.

Framework **0.10.4** adds the [five-process release walkthrough](docs/trading-walkthrough.md), which exercises recorded orders, a bounded ephemeral feed, capacity alerts, and cooperative shutdown.

Framework **0.10.5** documents the [qualified native policies and platforms](docs/milestones/milestone-10-native-qualification.md). The [release qualification report](benchmarks/results/milestone-10-release-qualification/REPORT.md) covers transport and resource measurements on macOS ARM64 and Linux ARM64.

## Build and test

Use CMake 3.20 or later, a C++20 toolchain with `<stop_token>` support, Boost headers, Python 3 and GoogleTest for tests. On macOS, use Xcode 26 or later for standard stop-token support. CMake fetches pinned versions of cpptoml for TOML and RE2 for regular expressions. Boost and Intel TBB may be used where warranted.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure
```

## Library linkage

The default build produces a static Angaria library. Use a separate build directory for shared linkage.

```sh
cmake -S . -B build-shared -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=ON
cmake --build build-shared --parallel 3
ctest --test-dir build-shared --output-on-failure
```

Use `-DBUILD_SHARED_LIBS=OFF` to select the static archive explicitly. CMake builds `libangaria.a` for static linkage, `libangaria.so` for shared linkage on Linux, or `libangaria.dylib` for shared linkage on macOS. The examples, tools and tests link the `angaria` target using the selected mode. For a CMake application that adds Angaria as a subdirectory, use `target_link_libraries(my_app PRIVATE angaria)` in either mode. Keep the shared dependencies available to the runtime loader when moving executables out of the build tree.

CI runs static and shared builds on Linux x86-64, Linux ARM64 and macOS ARM64. macOS x86_64 is available on request. Ordinary CI checks correctness and focused performance invariants without timing thresholds. The optional [public IPC comparison](docs/public-runtime-performance.md) compares both delivery modes with pinned classic nanomsg 1.3.0 using verified payloads, end-to-end latency and completed throughput.

## Learn the public API

Start with the [programmer primer](docs/primer.md). Its 41 runnable lessons use public Angaria calls with explicit configuration and error handling. They progress from Session creation through Queue messaging, replay, multi-input Sources and Publishing to endpoint waits, producer capacity, ephemeral Queues, recorded logs, labeled bounded bytes, structured Fields, shared text, and text serialization.

```sh
build/angaria_primer_15_receive /tmp/angaria-receive
build/angaria_primer_18_log_replay /tmp/angaria-receive /tmp/angaria-capture.bin
```

Choose fresh paths for the Session and export file. The replay lesson preserves producer and Queue order; it does not reconstruct the consumer's original execution schedule. Its flat export needs the matching retained catalog and contains no processing receipts or execution trace.

A `MessageView` borrows immutable message bytes and exposes the same `MessageHeader` as an owning `Message`. `copy_message(maxPayloadBytes)` preserves that header, payload and decoding context beyond runtime-handle lifetimes. A `Delivery` adds an acknowledgment token in acknowledged mode. Returning transport credit permits another send; it does not assert that the application processed a message. Accepted destination results expose their Queue sequence, and `QueueWriter::acknowledged_sequence()` reports a conservative committed processing lower bound.

Useful references:

- [Public API](docs/api.md), [TOML configuration](docs/configuration.md) and [terminology](docs/glossary.md).
- [Current storage format](docs/mapped-format.md), [producer logs](docs/producer-log.md), [recorded connections](docs/recorded-queue.md) and [acknowledgment progress](docs/recorded-acknowledged-progress.md).
- [Public interface direction](docs/public-interface.md), whose status table distinguishes implemented methods from later proposals.
- [Milestone 4 review history](docs/milestones/milestone-4.md) and [the independent messaging plan](docs/recorded-unacknowledged-delivery-plan.md).

`VERSION` is the framework version source. Development uses `0.<milestone>.<build>`, with a new build number for each PR; completion of the roadmap produces **1.0.0**. Framework, configuration, schema, portable record and native format versions are distinct.
