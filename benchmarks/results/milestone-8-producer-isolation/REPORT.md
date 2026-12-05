# Step 8.1 producer Task isolation

Framework **0.8.1** gives each producer Task its own optional byte and record limits and adds `Task::producer_capacity()`. The stored Task definition changes native Session format to **5.4**. The matched control is merged Milestone 7 framework **0.7.8** at `96e0f2b`. The candidate is `8c2a69886c31107c316d3937bbc50f65fab9cfb2`. This report covers Mac Studio. Neo benchmark results and final CI are pending. [Capacity API](../../../docs/api.md#producer-log-capacity) · [Runnable isolation lesson](../../../docs/primer.md#26-give-orders-and-telemetry-separate-producer-budgets)

## Correctness and capacity

Mac Studio passed **1,244 of 1,244** strict Release tests with `-Wall -Wextra -Werror`. The new tests exercise pre-seal lookup, byte and record exhaustion, exact retry, Partial append accounting, Task replacement, and independent progress. The diagnostic guard checks one committed-tail acquisition for a warm query before and after a retained prefix, with no allocation, file access, administrative gate acquisition, or prefix scan. The capacity API adds no work to an ordinary append or acknowledgment.

The benchmark uses one Session with separate order and telemetry producer Tasks, Queues, and Required Sources. Independent executables send and receive. Both revisions of the separate native comparison use identical default-budget workloads, including 64-byte direct and Publishing controls. The isolation control and pressure lanes run the 0.8.1 build with the same Queue geometry and order volume. Four rotations alternate condition order within each scenario. Every phase attempts and verifies 4,096 orders in the formal run. It checks the exact accepted sequence and payload, observed delivery and processing acknowledgment. The formal isolation cohort verified **229,376 orders** across **24 attempts**, including **114,688** orders under pressure.

- **Record exhaustion.** Telemetry accepted and drained 4,096 publications. It had **zero record slots** and **1,048,576 bytes** remaining when the next send returned `LogFull`. Orders continued during the live burst and while telemetry repeatedly exercised the full-log rejection.
- **Byte exhaustion.** Telemetry accepted and drained 4,096 publications of 1,024 bytes. Its encoded records left **64 append bytes** and **4,096 record slots**. The next send returned `LogFull` despite the remaining record slots. Orders continued in both phases.
- **Stalled and replaced consumer.** The telemetry consumer held an unacknowledged delivery, and a second send filled its only Queue credit. The next telemetry send returned `QueueFull`. Orders completed during the stall, while the old telemetry consumer was absent, and as an independent process attached, reissued the same Required delivery and drained both telemetry frames. Between **304 and 599** order acknowledgments fell inside the replacement benchmarks' measured attach-and-drain intervals.

## Mac Studio timing

The table gives the median order throughput in matched control and pressure attempts and the median of per-attempt delivery and acknowledgment p99 under pressure. The acknowledgment gap is the largest interval between successive acknowledged orders within a phase, summarized across the attempts.

| Telemetry scenario | Phase | Control throughput (k orders/s) | Pressure throughput (k orders/s) | Pressure delivery p99 (µs) | Pressure acknowledgment p99 (µs) | Pressure maximum ACK gap (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Record limit | Burst | 1,018.6 | 1,154.9 | 100.0 | 100.0 | 90.5 |
| Record limit | Exhausted | 1,219.2 | 1,275.6 | 77.5 | 77.5 | 98.5 |
| Byte limit | Burst | 1,037.0 | 881.3 | 96.0 | 96.0 | 1,018.5 |
| Byte limit | Exhausted | 1,286.7 | 1,123.4 | 83.5 | 84.0 | 160.5 |
| Consumer replacement | Stalled | 971.9 | 1,048.5 | 85.5 | 86.0 | 575.0 |
| Consumer replacement | Absent | 1,147.8 | 1,221.6 | 84.5 | 84.5 | 139.5 |
| Consumer replacement | Replacement | 1,150.1 | 1,221.5 | 84.5 | 85.0 | 135.5 |

In the byte-limit exhausted phase, median paired order throughput declined **13.7%** (range **−20.5% to +14.5%**). The byte-limit burst recorded one **861 µs** acknowledgment p99 under pressure and a pressure acknowledgment-gap median of **1.02 ms**. The paired ranges remain wide. These checks establish independent capacity and continued progress within the tested envelope. Both paths still share CPU, memory and filesystem resources.

The preflight and postflight logs record Mac Studio's CPU and active processes. Four background Codex processes were using about one core each before the measured cases. The paired timing observations describe that loaded host.

![Mac Studio order-path throughput and latency under telemetry pressure](order-path-pressure.png)

### Matched native controls

The separate same-host 0.7.8 and 0.8.1 comparison covers sparse, burst, sustained, high-credit and immediate lanes. Both release builds use the same adapter and the same default-budget workloads. The expectation is stable ordinary send performance, since status sampling adds no append step.

In four initial rounds, immediate direct Required throughput fell **6.8%** by paired median (range **−8.5% to −3.2%**). Immediate Publishing None throughput fell **8.4%** (range **−41.3% to −4.0%**). An independent six-round comparison under measured background load returned mixed directions. Its paired throughput changes were **+1.0%** (range **−6.7% to +9.5%**) for immediate direct Required and **+11.1%** (range **−15.7% to +21.1%**) for immediate Publishing None. Direct Required acknowledgment p99 medians were **95.5 → 102.0 µs**, with a matched range of **−51.3% to +106.3%**. The ranges describe observed Mac variability under the recorded load.

Strict replay verified **6 isolation smoke**, **24 formal isolation**, **30 native smoke**, **120 initial native**, and **180 repeat native** attempts. [Isolation summary](mac-isolation-comparison-summary.json) · [Four-round native summary](mac-native-comparison-summary.json) · [Six-round native summary](mac-native-confirmation-summary.json) · [Provenance](mac-provenance.json) · [Archive and restoration](ARCHIVE.md)
