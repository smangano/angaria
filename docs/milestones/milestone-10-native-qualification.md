# Milestone 10 native qualification

Step **10.5**, framework **0.10.5**, checks the release policies under concurrent traffic, blocked peers, process replacement, exhausted resources, and history reclamation. The [five-process walkthrough](../trading-walkthrough.md) shows the operator and application paths together. Use the [benchmark report](../../benchmarks/results/milestone-10-release-qualification/REPORT.md) for tested configurations, measurements, and archived evidence.

## Platforms and compatibility

| Native platform | Spin | EventFd | Hosted functional qualification |
| --- | --- | --- | --- |
| Linux x86-64 | Supported | Supported | Automatic, static and shared |
| Linux ARM64 | Supported | Supported | Automatic, static and shared |
| macOS ARM64 | Supported | `UnsupportedPolicy` | Automatic, static and shared |
| macOS x86-64 | Supported | `UnsupportedPolicy` | [Manual, static](../native-storage.md#request-macos-x86_64-qualification) |

The wait columns describe availability for recorded Sources. Ephemeral Sources use Spin on every platform. A passing hosted job qualifies the tested build for its operating system and processor architecture. The [benchmark report](../../benchmarks/results/milestone-10-release-qualification/REPORT.md) lists the measured workloads and systems separately.

### Reusing a Session

Use matching programs, tools, and libraries on the same host. Before attachment, Angaria checks the stored native format, synchronization revision, required capabilities, and the live application binary interface (ABI) profile, which identifies the operating system and processor architecture. Native Session format **5.13** uses connection format **5.3**, producer log format **3.3**, Source progress format **3.0**, and synchronization revision **2**. [Native layout](../mapped-format.md) · [Rejection tests](../../test/test_mapped_superblock.cpp)

- **Process replacement with the same configuration.** Attach to the existing compatible Session to recover recorded work. Recorded history remains available subject to retention. Delivery resumes according to the Source's acknowledgment and delivery policies.
- **Older native format or another platform profile.** Create a fresh Session on the target. Angaria rejects an incompatible directory before recovery or mutation. If you need the previous recording, preserve the directory and use the matching build and native profile for inspection or export. [Controller compatibility tests](../../test/test_session_controller.cpp) · [Operator inspection](../operator-inspection.md)
- **Ephemeral endpoints when upgrading.** Stop both endpoints and reopen them with matching builds. Live frames are scoped to their shared-memory generation. The 0.10.15 review changed the live ephemeral ABI. [Ephemeral lifetime](../ephemeral-queue.md#close-crash-and-replacement)
- **Changes to a sealed catalog.** Create a fresh Session if you need to change schemas or topology after messaging has started. Before starting endpoints, validate configuration and register and activate the complete catalog. [Configuration limits](../configuration.md#messaging-admission-and-policy-binding)

The framework version, configuration version, and storage formats serve different purposes. Supported TOML schema versions **1–7** create the current native format. Portable message-record encoding **1** is for completed exports. The inspection tool still uses the matching Session catalog to interpret captured payloads. [TOML configuration](../configuration.md) · [Portable records](../message-record.md)

The recovery tests exercise process termination on a running host with a coherent local filesystem. They establish no power-loss durability or network-filesystem guarantees.

## Messaging policies

Transport credit is room for another accepted message. Processing acknowledgment marks work completed by a consumer. Returning recorded Queue credit does not acknowledge processing or free recording space. In Required mode, a Source holds one active delivery token. With None it returns a borrowed view. Copy the view before its lifetime ends if the bytes must outlive the Source operation. [Receiving and progress](../public-runtime-admission.md#receiving-and-processing-progress) · [Borrow rules](../endpoint-waits.md#receive-progress-and-borrows)

| Profile | Admitted combinations | Backpressure, replacement, and history |
| --- | --- | --- |
| Bounded recorded, fixed or segmented | Direct delivery and All or Partial Publishing. An input can use `recover_from_log` or `allow_loss`. A recorded Source uses Required or None, any of the four Source selection policies, and a wait backend from the platform table. | Reliable direct sends return `QueueFull` or can use a bounded, cancelable `send_wait`. Allowed-loss sends bypass the transport credit check and the Source can report a `DeliveryGap`. An exhausted producer byte or record budget returns `LogFull`. Accepted history stays available for replay, including accepted records skipped by allowed-loss delivery. |
| Disk-limited recorded | Reliable direct Queues, None at each Source, and configured segment size. Explicit reclamation requires exactly one outgoing Queue for that producer. | Queue credit remains finite. A failed space allocation returns `LogFull` and committed frames remain readable. Reclamation can discard complete eligible extents through returned credit after the relevant Source and archive readers close. Expired IDs return `HistoryUnavailable`. |
| Ephemeral | Direct send from a distinct producer Task with a dedicated one-input Source. Configure Spin, Strict, and None. | Bounded shared-memory slots retain live frames until the Source returns credit. Either endpoint's replacement can retire the old generation. Reopen both endpoints after `QueueReset` to resume. An ephemeral Queue has no replay history. |

A recorded Source may mix reliable and allowed-loss inputs under one acknowledgment mode. Its ready-input policies are RoundRobin, Strict priority, Fair with proportional message budgets, and WeightedRandom. Direct reliable waits follow the Source's wait backend. Publishing makes immediate acceptance decisions. All-destination Publishing rejects the whole attempt when any reliable destination lacks credit. Partial Publishing can accept ready routes and explicitly retry the rejected routes with the saved publication ID. [Source selection](../source-selection-contract.md#selection-policies) · [Publishing](../publishing-contract.md) · [Endpoint waits](../endpoint-waits.md)

Recorded and ephemeral Queues accept fixed Binary schemas or bounded byte schemas labeled OpaqueBytes, FIX TagValue, or SBE. Setup binds each Queue to the sealed catalog. Linux EventFd peer discovery needs a shared network namespace, same-user peers, and readable `/proc/locks` in a compatible PID namespace. If discovery or a wake fails, the watchdog rechecks committed state. Wait deadlines govern continued waiting. Scheduling and work past a cancellation point can delay the return. [Payload profiles](../bounded-byte-payloads.md) · [Linux notification resources](../endpoint-waits.md#linux-notification-resources)

## Failure and operating limits

| Condition | What the qualification exercises |
| --- | --- |
| Concurrent traffic and a blocked peer | [Connection independence](../../test/test_recorded_queue_independence.cpp) and [multi-input independence](../../test/test_recorded_multi_source_independence.cpp) cover an offline full route and a peer paused at commit or in recovery. [Source qualification](../../test/test_public_source_qualification.cpp) checks all four schedulers across input layouts and both acknowledgment modes, including mixed reliable and allowed-loss inputs. |
| Bounded waits and cancellation | [Credit waits](../../test/test_public_credit_wait.cpp) check timeouts, stop requests, exact-ID status, and progress of another writer while one Queue's waiter is parked. [Receive EventFd](../../test/test_public_eventfd.cpp) and [credit EventFd](../../test/test_public_credit_eventfd.cpp) check Linux wakeup, recheck, cancellation and replacement. |
| Process termination and replacement | [Direct Queue restart](../../test/test_recorded_queue_restart.cpp), [multi-input restart](../../test/test_recorded_multi_source_recovery.cpp), and [Publishing restart](../../test/test_recorded_publishing_restart.cpp) check exact acceptance, independent credit repair, processing recovery, and retained retries. [Ephemeral tests](../../test/test_public_ephemeral_queue.cpp) check slot bounds, stale-generation rejection and a borrow held across peer replacement. Controlled crash checkpoints are private test infrastructure. |
| Producer budgets, rotation, and filesystem exhaustion | [Producer capacity tests](../../test/test_public_producer_capacity.cpp) separate Queue credit from producer byte and record limits and exercise separate producers with one stalled peer. [Segment tests](../../test/test_producer_log_segments.cpp) check interrupted rotation, allocation failure on a disposable volume, and continued delivery and exact-ID retry. |
| Retention and replay | [Retention tests](../../test/test_producer_log_segments.cpp) check retained identity and interrupted cleanup. [Archive tests](../../test/test_log_archive.cpp) distinguish an expired prefix from a request beyond the frozen cut. Reopened Sources may redeliver recorded work. Keep application effects idempotent where a repeat would be harmful. |
| Operator and application workflow | [Configuration conversion](../../test/configuration_tools.py) checks equivalent configuration through the TOML loader. The [five-process release walkthrough](../trading-walkthrough.md) tests order progress while telemetry is full, capacity alerts, cancellation, orderly close and exact replay. |

Separate producers and Sources isolate their Queue credit, log budgets, and progress. They can still compete for CPU, memory, and shared-volume space. Use producer capacity and Queue pressure to observe those independent limits. The ephemeral mapping size is bounded per live generation. A borrowed view can keep a retired mapping alive during replacement. A disk-limited producer bounds its active mappings by segment geometry and topology. Process memory, application-owned copies, and the operating system's file cache have separate lifetimes. [Producer log resources](../producer-log.md#disk-limited-recording) · [Ephemeral mapping lifetime](../ephemeral-queue.md#close-crash-and-replacement) · [Operator queries](../operator-inspection.md#observe-a-producer-or-queue)

## Reproduce the qualification

Run the native tests in a strict Release build with `ANGARIA_ENABLE_DIAGNOSTICS=ON`. The full suite also runs the primer and the trading walkthrough.

```sh
ctest --test-dir build --output-on-failure
./build/angaria_config validate examples/primer/trading-release.toml
```

The filesystem exhaustion test opts in separately. Set `ANGARIA_DISK_TEST_VOLUME` to a disposable mounted filesystem no larger than **96 MiB** with at least **4 MiB** initially available. The check fills that filesystem and verifies the prior committed frames remain readable and the exact rejected ID is reusable after space is freed.

```sh
ANGARIA_ISOLATED_DISK_TEST=1 TMPDIR="$ANGARIA_DISK_TEST_VOLUME" \
  ctest --test-dir build --verbose \
  -R '^DiskLimitedProducerLog[.]CapacityLimitedVolumePreservesPublicReceiveReplayAndRetry$'
```

The functional matrix describes admitted combinations. The timing report identifies the subset measured, separates delivery latency from completed-message throughput, and gives CPU, memory and storage observations for the tested workloads. Restore the raw evidence before reproducing published metrics. [Performance and archive instructions](../../benchmarks/results/milestone-10-release-qualification/REPORT.md)
