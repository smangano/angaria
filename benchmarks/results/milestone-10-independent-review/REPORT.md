# Milestone 10 independent review remediation

Framework **0.10.15** addresses PR #133. The reviewed baseline was `2a6306e` (0.10.14). [Independent review](https://github.com/smangano/angaria/pull/133)

The benchmark follow-up compares the exact Milestone 10 base and remediated runtime on dedicated macOS ARM64 and Linux ARM64. It includes nanomsg for recorded fixed-size, mixed-size, FIX, and JSON IPC, plus matched linkage, QueueFull, and operator plots. [Matched benchmark report and figures](BENCHMARKS.md)

Reciprocal builds reproduced the one-credit macOS loss by changing only the QueueFull diagnostic strings. On Linux, exact-base relinks reproduced the scale of the saturated p99 increase. The report also includes the reciprocal catalog and pressure-sampling controls. [Regression isolation report and figures](REGRESSION-ISOLATION.md)

The yield-cadence follow-up found repeatable gains from yielding on every fourth known `QueueFull` rejection in one-credit recorded None. The opt-in worker setting covers ephemeral sends and recorded buffered and owning retries. [Wait-site results and figures](../wait-site-yield-cadence/FINDINGS.md) [Comparison worker qualification](../wait-site-yield-cadence/WORKER-VALIDATION.md)

## Findings and checks

| Finding | Change and qualification |
| --- | --- |
| Inherited producer record budgets | The TOML preflight uses the same effective bounded and disk-limited producer budgets as runtime admission. Validation and creation reject an insufficient inherited budget, and a valid Task override opens its writer. |
| Effective Task recording profile | The Session report derives recording from outgoing Queues. It reports ephemeral-only and ID-only Tasks without a message retention budget. The five-process walkthrough checks the Task rows. |
| Idle Audit shutdown | The Audit role confirms an active receive before acknowledging the wait. Shutdown joins both a canceled receive and one that has already timed out. The walkthrough exercises both paths. |
| Converted directory spelling | Absolute path construction preserves terminal separators and final dot components. The tool tests compare the original native TOML rejection against JSON, XML, and YAML conversion. |
| Segment sweep preflight | Every segment size must have a measured boundary. The planner rejects the 52/53 KiB, 32-message cohort and admits the 96-message control. |
| Shared catalog | Sealed recorded Queue and Source bindings share one immutable Registry snapshot. Cold and repeated pressure checks observe the same empty Queue at three topology sizes. |
| Rendered replay | Inspection caches compiled codecs by exact schema within the configured catalog budget. The comparison renders 1,000 retained messages and compares output bytes across revisions. |
| Ephemeral full Queue allocations | The expected QueueFull error uses short diagnostic strings. The focused test recorded **zero allocations over 1,000 rejections**. The review measured 1,000 allocations for the same count before the fix. |
| Operator scan limits | Producer status, Queue pressure, and replay accept overrides for the existing scan limits. Replay also accepts the existing record and text limits. The walkthrough verifies budget rejection and successful overrides. A separate segmented producer reservation above 1 GiB passed all three commands with an explicit byte budget. |
| Ephemeral pressure generations | A sample includes a generation ID that changes on same-claim reopen. The live shared-memory ABI is revised. Stop and reopen both endpoints with matching builds when upgrading. |
| Exact file attachment | `FileAttachmentPolicy::ExactWireLayout` checks supplied exact schemas, ordered Field IDs, and Field representations. Tests preserve the default policy and reject reordered equal-width Fields in strict mode. |
| Borrowed decoder lifetimes | Compile-time checks reject temporary owning vectors and arrays and admit lvalue buffers and borrowed spans. |
| Converter deployment | CMake copies both scripts next to the built validator. A shared build using a custom runtime binary directory passed conversion with default validator discovery. |
| Missing retained provenance | The verifier compares the expected file set before hashing. A regression test omits the CMake cache. All 108 hosted QueueFull trials still replay from the original archive. |
| Concurrent pressure sampling | Live tests return credit while sampling both Queue profiles and retire an ephemeral endpoint during sampling. Successful samples conserve credit. Deterministic tests force retry exhaustion, retirement, and a broker disconnect before descriptor transfer. |
| Independent-process linkage | Static and shared builds run the same Linux ARM64 transport worker, with matched separate producer and consumer processes and verified completions. |

## Operator measurements

Medians are across six alternating baseline/candidate pairs per cell. Each pressure sample uses a fresh observer process, then immediately repeats the query. The empty topology has two Tasks and one schema. Replay measures formatted inspection of 1,000 accepted eight-byte messages in a fresh process, excluding fixture setup and file output. Each replay schema references one Field. Every replay result matched the corresponding baseline bytes. The expected changes were lower cold time and memory at large topologies, and lower render time as the number of registered Fields increased.


| Platform | Queues | First pressure query (ms), baseline → candidate | Repeat (ms), baseline → candidate | Peak RSS (MiB), baseline → candidate |
| --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | 4 | 0.148 → 0.142 | 0.078 → 0.079 | 3.5 → 3.5 |
| macOS ARM64 | 64 | 0.856 → 0.725 | 0.132 → 0.128 | 5.8 → 4.2 |
| macOS ARM64 | 512 | 65.273 → 58.924 | 1.205 → 1.077 | 96.2 → 13.8 |
| Linux ARM64, pinned | 4 | 0.274 → 0.274 | 0.108 → 0.114 | 17.1 → 17.1 |
| Linux ARM64, pinned | 64 | 2.978 → 2.601 | 0.287 → 0.283 | 17.1 → 17.1 |
| Linux ARM64, pinned | 512 | 200.183 → 156.250 | 4.111 → 3.795 | 87.3 → 17.1 |

| Platform | Registered Fields | Time to render 1,000 records (ms), baseline → candidate |
| --- | ---: | ---: |
| macOS ARM64 | 1 | 1.28 → 1.05 |
| macOS ARM64 | 64 | 3.21 → 1.07 |
| macOS ARM64 | 512 | 17.78 → 1.18 |
| Linux ARM64, pinned | 1 | 3.74 → 2.97 |
| Linux ARM64, pinned | 64 | 10.99 → 4.01 |
| Linux ARM64, pinned | 512 | 53.07 → 3.81 |

The 512-Queue peak fell by about 86% on macOS ARM64 and 80% on Linux ARM64. Cold time still rises with topology size. The first two Linux cohorts used ordinary process scheduling. The smallest pressure and render cases varied in both directions. The slower small-case medians from the second cohort did not reproduce when both revisions ran on the same CPU. The two unpinned cohorts and the pinned repeat are all retained. The operator candidate was `781f08b`.

## Static versus shared IPC on Linux ARM64

Both linkage builds used `00a6bc3` (0.10.15) and the same Release compiler flags, with diagnostics disabled. The later pressure-only sampling refactor was qualified in the operator runs. Two independent processes ran on the same fixed CPU pair. Each trial delivered 16,384 measured messages with 128 warmup messages and 64 Queue credits. Each cell is the median of five trials per linkage, with alternating order. Delivery latency is elapsed time from the offer timestamp to receive. Throughput counts verified completed messages and includes processing acknowledgments in Required mode.

| Payload (bytes) | Mode | Offer rate (messages/s) | Static completed throughput (kmsg/s) | Shared completed throughput (kmsg/s) | Static delivery p99 (µs) | Shared delivery p99 (µs) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 64 | None | Saturation | 820.59 | 798.68 | 54.88 | 83.00 |
| 64 | None | 100,000 | 100.00 | 100.00 | 5.16 | 5.32 |
| 64 | Required | Saturation | 473.22 | 453.84 | 177.76 | 188.72 |
| 64 | Required | 100,000 | 100.00 | 100.00 | 9.20 | 9.20 |
| 1024 | None | Saturation | 225.10 | 224.18 | 34.04 | 39.96 |
| 1024 | None | 100,000 | 99.99 | 99.99 | 17.60 | 20.48 |
| 1024 | Required | Saturation | 197.07 | 193.64 | 371.28 | 376.16 |
| 1024 | Required | 100,000 | 99.99 | 99.99 | 47.16 | 47.48 |

Shared linkage completed the offered rate in every paced workload. It delivered 0.4–4.1% fewer messages per second under saturation, where delivery p99 also rose. The widest p99 change was 54.88 → 83.00 µs for saturated 64-byte None. These runs qualify the measured process-to-process workloads. The earlier same-process measurements used a different completion boundary. Static remains the default linkage. [Original linkage qualification](../library-linkage/REPORT.md)

## Native checks and retained evidence

Strict Release at `37b19c1` ran 1,358 macOS ARM64 and 1,373 Linux ARM64 CTest entries with no failures. The default suites skipped the one opt-in real exhaustion test, which passed separately on both platforms at `781f08b`. The delayed Audit shutdown and the five-process outcomes passed. The live two-size sweep rejected 32 measured messages before collecting and verified the 96-message control.

The first hosted Linux ARM64 shared run failed while an observer sampled a retiring ephemeral Source. A broker that closed an already connected client before sending its descriptor was reported as a protocol error. A controlled socket test reproduced that error on both native platforms. At `37b19c1`, broker discovery treats that disconnect as unavailable and can try the other broker. Malformed replies still report an I/O error. The socket regression and both ephemeral pressure tests passed 100 repetitions each on both native platforms. The fix runs during broker discovery, outside steady-state sending and receiving. The archive preserves the initial hosted log and native attempts in `angaria-pr133-broker-qualification.tar.gz`. [Initial hosted failure](https://github.com/smangano/angaria/actions/runs/48296592062/job/148277525155)

The archive ID is `2026-12-09-independent-review-781f08b`. It retains configure and test output, every benchmark cohort and setup failure, worker provenance, raw process transcripts and samples, both driver scripts, and the replay verifier. The checked-in benchmark entry point is `angaria_operator_scaling`. Prepare a Session with `prepare` and run each `pressure` or `render` observation in a separate process. [Operator worker](../../operator_scaling.cpp) · [Archive checksums](evidence.json)

Restoring the archive and rerunning its replay driver verifies all 80 IPC attempts, including 1,310,720 measured deliveries. The raw paired results and actual command arguments remain separate from the medians in this report.

From this repository root, set `ANGARIA_BENCHMARK_ARCHIVE` to the archived directory and run the original-input checks.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-review-replay.XXXXXX")
tar -xzf "$archive/macos-arm64-operator.tar.gz" -C "$scratch" measurements-qualified
tar -xzf "$archive/linux-arm64.tar.gz" -C "$scratch"
tar -xzf "$archive/linux-arm64-operator-pinned.tar.gz" -C "$scratch"
python3 -B "$archive/angaria-pr133-replay.py" "$PWD" \
  "$scratch/measurements-qualified" "$scratch/evidence/operator" \
  "$scratch/evidence/operator-qualified" "$scratch/pinned-operator/measurements" "$scratch/evidence/linkage"
```
