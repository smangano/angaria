# Milestone 10 completion review

Angaria **1.0.0** integrates the original ten-milestone roadmap into `main`. Milestone 10 adds inspection, replay by Queue sequence, configuration conversion, and an operating walkthrough. It also qualifies native profiles, adds shared-library linkage, and incorporates the pre-release performance and independent-review fixes. [Changelog](../../CHANGELOG.md#100--first-stable-release) · [Supported platforms and policies](milestone-10-native-qualification.md)

| Operating task | Public behavior | Runnable lesson |
| --- | --- | --- |
| Inspect a running Session | Read native topology, Task ownership, producer capacity, and Queue pressure. | [38. Inspect a Session as an operator](../primer.md#38-inspect-a-session-as-an-operator) |
| Recover a selected part of the recording | Read the retained sequence range and replay an explicit range. History can expire under explicit reclamation. | [39. Replay a specific Queue sequence](../primer.md#39-replay-a-specific-queue-sequence) |
| Prepare a configuration | Convert JSON, XML, or YAML to TOML and validate through the common native loader. | [40. Convert and validate a configuration](../primer.md#40-convert-and-validate-a-configuration) |
| Run recorded orders beside live telemetry | Exercise separate producer budgets, a full ephemeral Queue, cooperative shutdown, and exact replay of accepted orders across five processes. | [41. Watch, stop, and replay the five-process application](../primer.md#41-watch-stop-and-replay-the-five-process-application) |

The primer keeps the beginner sequence and uses its compiled examples as the reference. The 1.0.0 examples and operator tools should come from the same build. [Build the examples](../primer.md#build-the-examples) · [Session compatibility](milestone-10-native-qualification.md#reusing-a-session)

## Qualification

The 1.0.0 release measurements compare the release build with nanomsg on the dedicated macOS ARM64 and Linux ARM64 hosts and hosted Linux x86-64. The dedicated runs also compare against the merged Milestone 10 build. The report includes the fixed and mixed transport results, the Linux mixed-payload None follow-up, and the composed workload under pressure. [1.0.0 measurements, graphs, and archive](../../benchmarks/results/release-1-0-0/REPORT.md)

The native qualification covers concurrent traffic, blocked peers, process replacement, resource exhaustion, and retention. The platform matrix lists the supported wait backends and the builds exercised in hosted CI. The performance report records latency, completed throughput, CPU, memory, and recording growth for the measured workloads. [Native qualification](milestone-10-native-qualification.md) · [Measurements and graphs](../../benchmarks/results/milestone-10-release-qualification/REPORT.md)

The independent review includes same-host comparisons with its Milestone 10 base and with nanomsg, including FIX and JSON payloads. Its follow-ups isolate the one-credit macOS QueueFull throughput cost of shorter diagnostic strings and document Linux 64-byte None timing variation. The one-credit yield-cadence follow-up is a benchmark option for application retry loops. [Review and tradeoffs](../../benchmarks/results/milestone-10-independent-review/REPORT.md) · [Yield-cadence results](../../benchmarks/results/wait-site-yield-cadence/FINDINGS.md)
