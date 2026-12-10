# Changelog

See [VERSION](VERSION) for this checkout and the [roadmap](ROADMAP.md#versioning) for the versioning policy. The milestone entries preserve the sequence of development changes.

## 1.0.0 — First stable release

Angaria 1.0.0 completes Milestone 10 and the original roadmap. The C++20 library supports recorded and ephemeral messaging on one host, selectable processing acknowledgment, fan-in and fan-out, bounded waits, and replay of retained history. It builds as a static or shared library. [Build and first use](README.md) · [Supported platforms and policies](docs/milestones/milestone-10-native-qualification.md)

- Declare Tasks, schema, and topology in TOML. The configuration tools validate TOML and convert JSON, XML, or YAML into the same loader. [Configuration tools](docs/configuration-tools.md)
- Inspect native Sessions, live ownership, Queue pressure, and retained ranges. Replay a selected Queue sequence range or export retained messages. [Operator guide](docs/operator-inspection.md)
- Carry typed Binary Fields or exact-length application bytes labeled OpaqueBytes, FIX TagValue, or SBE. Typed values can be serialized as JSON, XML, CSV, or text. [Payload profiles](docs/bounded-byte-payloads.md) · [Serialization](docs/serialization.md)
- Work through 41 runnable primer lessons, ending with a five-process application that demonstrates load isolation, cooperative shutdown, and targeted replay. [Primer](docs/primer.md) · [Trading walkthrough](docs/trading-walkthrough.md)
- Use the documented native-format checks when reusing a Session. A framework version change does not automatically change the TOML schema, mapped formats, or synchronization revision. [Session compatibility](docs/milestones/milestone-10-native-qualification.md#reusing-a-session)

[Milestone 10 completion review and qualification](docs/milestones/milestone-10-completion.md)

## Milestone 10 development

| Version | Changes |
| --- | --- |
| 0.10.15 | Resolved the independent Milestone 10 review findings. Configuration preflight checks inherited budgets, operator tools report effective recording and accept scan limits, and ephemeral pressure exposes its live generation. Added exact wire-layout attachment and hardened borrowed-record decoding and release qualification. [Remediation and benchmark evidence](benchmarks/results/milestone-10-independent-review/REPORT.md) |
| 0.10.15 | Fixed findings from the independent review, including inherited budget admission, observation during live pressure and replacement, configuration conversion, and replay. Added the opt-in QueueFull retry-cadence benchmark. [Review fixes and measured tradeoffs](benchmarks/results/milestone-10-independent-review/REPORT.md) |
| 0.10.14 | Aligned the [primer](docs/primer.md), API reference, and [native support matrix](docs/milestones/milestone-10-native-qualification.md#platforms-and-compatibility). Documented when to reuse a Session or create a fresh one. |
| 0.10.13 | Reorganized the [README](README.md) around setup and first use. Added this changelog and documented how to [replay archived release evidence](benchmarks/results/milestone-10-release-qualification/ARCHIVE.md#restore-and-replay). |
| 0.10.12 | Added optional [shared library builds](README.md#library-linkage) and qualified static and shared linkage in native CI. Documented benchmark systems by their [platform specifications](docs/performance-environments.md). |
| 0.10.11 | Reduced work on direct ephemeral sends that return `QueueFull`. [Qualification](benchmarks/results/tier2-ephemeral-queue-full/REPORT.md) |
| 0.10.10 | Reused empty Source inputs while their producer log tails remain unchanged. [Qualification](benchmarks/results/source-empty-cut/REPORT.md) |
| 0.10.9 | Reused decoded record data on shared-log receives. [Qualification](benchmarks/results/shared-log-receive/REPORT.md) |
| 0.10.8 | Added a benchmark command and documented how to [run a segment-size sweep](docs/public-runtime-performance.md#tune-producer-segment-size) on the target system. [Qualification](benchmarks/results/segment-tuning/REPORT.md) |
| 0.10.7 | Encoded Required-mode delivery progress with native-width operations. [Qualification](benchmarks/results/native-width-progress/REPORT.md) |
| 0.10.6 | Added benchmark controls for payload work and scheduled latency. [Benchmark overhead study](benchmarks/results/benchmark-overhead/REPORT.md) |
| 0.10.5 | Qualified [native profiles](docs/milestones/milestone-10-native-qualification.md) under concurrent traffic, blocked peers, process replacement, resource exhaustion, and retention. [Measurements and evidence](benchmarks/results/milestone-10-release-qualification/REPORT.md) |
| 0.10.4 | Added the [five-process trading walkthrough](docs/trading-walkthrough.md) with capacity alerts, an ephemeral feed, cooperative shutdown, and recorded replay. |
| 0.10.3 | Added [configuration validation and conversion](docs/configuration-tools.md). JSON, XML, and YAML inputs convert to TOML for the native loader. |
| 0.10.2 | Added live producer and Queue resource status and replay of retained Queue sequence ranges. [Operator guide](docs/operator-inspection.md) |
| 0.10.1 | Added Session topology and Task ownership inspection through `angaria_inspect`. [Operator guide](docs/operator-inspection.md) |

## 0.9.9 — Milestone 9 integration

Expanded the message schema and serialization options. [Completion review](docs/milestones/milestone-9-completion.md) · [Integration benchmark](benchmarks/results/milestone-9-integration/REPORT.md)

- **0.9.1** added bounded byte schemas labeled [FIX TagValue and SBE](docs/labeled-payloads.md).
- **0.9.2** added [Binary scalar formats](docs/scalar-formats.md) for wide bit masks, dates and times, durations, sequence numbers, and GUIDs.
- **0.9.3** added fixed [arrays, tuples, and repeating groups](docs/compound-fields.md).
- **0.9.4** added [Symbols and configurable UTF-8 string pools](docs/text-pools.md).
- **0.9.5** added [Field constraints, units, and checked bit-mask operations](docs/field-operations.md).
- **0.9.6** added [JSON, XML, CSV, and plain-text serialization](docs/serialization.md) for scalar and compound values.
- **0.9.7–0.9.8** [qualified the formats](docs/milestones/milestone-9-native-qualification.md) and optimized the Source receive path. The completion review links the measurements and tradeoffs.

## 0.8.7 — Milestone 8 integration

Separated live Queue capacity from retained history and qualified recorded and ephemeral workloads together. [Completion review](docs/milestones/milestone-8-completion.md) · [Integration benchmark](benchmarks/results/milestone-8-integration/REPORT.md)

- **0.8.1** added independent producer Task byte and record budgets and a capacity query. [Capacity example](docs/primer.md#26-give-orders-and-telemetry-separate-producer-budgets)
- **0.8.2** added [fileless ephemeral Queues](docs/ephemeral-queue.md).
- **0.8.3** added [on-demand segments](docs/producer-log.md#on-demand-producer-segments) for bounded recorded logs.
- **0.8.4** added [disk-limited recording](docs/producer-log.md#disk-limited-recording) with a bounded active mapping set and finite Queue credit.
- **0.8.5** added explicit [reclamation of consumed history](docs/producer-log.md#recorded-retention-and-reclamation) for eligible recorded producers.
- **0.8.6** [qualified the combined profiles](docs/milestones/milestone-8-native-qualification.md) under backlog, pressure, and replacement.

## 0.7.8 — Milestone 7 integration

Added [bounded byte payloads](docs/bounded-byte-payloads.md) to recorded direct and Publishing endpoints. Added [cancelable receive, Linux EventFd notifications, and bounded producer waits for Queue credit](docs/endpoint-waits.md). [Completion review](docs/milestones/milestone-7-completion.md) · [Integration benchmark](benchmarks/results/milestone-7-integration/REPORT.md)

## 0.6.8 — Milestone 6 integration

Added Publishing Queue Sets for recorded fan-out. The steps introduced the contract and private append path, then public all-destination acceptance, partial acceptance and outcome lookup, exact retry, and interruption recovery. The milestone qualified those behaviors in the [five-process trading simulation](docs/primer.md#22-run-a-five-process-trading-simulation). [Publishing contract](docs/publishing-contract.md) · [Completion review](docs/milestones/milestone-6-completion.md) · [Integration benchmark](benchmarks/results/milestone-6-integration/REPORT.md)

## 0.5.9 — Milestone 5 integration

Added multi-input Sources with independent Queue order and progress. The four selection policies support Required or None acknowledgment and reliable or configured allowed-loss delivery. [Completion review](docs/milestones/milestone-5-current-completion.md) · [Integration benchmark](benchmarks/results/milestone-5-integration/REPORT.md)

- **0.5.1–0.5.3** defined the [multi-input Source contract](docs/source-selection-contract.md), added Strict and RoundRobin, and qualified interrupted issuance, acknowledgment, release, close, and recovery.
- **0.5.4–0.5.5** added Fair message budgets and WeightedRandom selection, with Required-mode scheduler progress retained on reopen.
- **0.5.7** added configured allowed loss with exact `DeliveryGap` ranges and retained replay. [Allowed-loss example](docs/primer.md#20-skip-stale-delivery-without-losing-replay)
- Source studies recorded latency and throughput tradeoffs, including remaining acknowledged-throughput deficits against the Milestone 4 control. [Source selection](benchmarks/results/milestone-5-source-selection/REPORT.md) · [Hot path](benchmarks/results/milestone-5-source-hot-path/REPORT.md) · [Reader progress](benchmarks/results/milestone-5-reader-progress/REPORT.md) · [Receipt cache](benchmarks/results/milestone-5-receipt-cache/REPORT.md)

## 0.4.45 — Milestone 4 follow-up integration

Integrated the unconstrained Binary payload validation optimization from **0.4.44**. [Follow-up review](https://github.com/smangano/angaria/pull/81)

## 0.4.43 — Milestone 4 integration

Introduced the independent recorded runtime behind the public QueueWriter and single-input Source APIs. The final steps admitted the runtime in **0.4.39**, reduced fork-aware ownership check overhead in **0.4.40**, recorded the next Source design in **0.4.41**, and qualified ordinary sends and both acknowledgment modes across 1,200 retained attempts in **0.4.42**. [Completion review](docs/milestones/milestone-4-current-completion.md) · [Final qualification](benchmarks/results/milestone-4-final-qualification/README.md)

## 0.3.7 — Milestone 3 integration

Added typed Binary payloads, Logical Fields, portable message records, capture, generic inspection, and a process exchange example. [Completion review](docs/milestones/milestone-3.md#completion-and-integration)

## 0.2.14 — Milestone 2 integration

Added the bounded native Registry, public Session and Task lifetimes, schema and topology registration, TOML factories, and read-only Registry inspection. [Milestone review](docs/milestones/milestone-2.md)

## Milestone 1 — Unversioned design integration

Defined the Session, Registry, Tasks, Queue Sets, and the policy and ownership model for later implementation. [Design review](docs/milestones/milestone-1.md)
