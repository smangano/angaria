# Step 8.1 producer Task isolation

Framework **0.8.1** gives each producer Task its own optional byte and record limits and adds `Task::producer_capacity()`. The stored Task definition changes native Session format to **5.4**. Use fresh development Sessions. The matched control is merged Milestone 7 framework **0.7.8** at `96e0f2b`. Both hosts timed candidate `8c2a69886c31107c316d3937bbc50f65fab9cfb2`. [Capacity API](../../../docs/api.md#producer-log-capacity) · [Runnable isolation lesson](../../../docs/primer.md#26-give-orders-and-telemetry-separate-producer-budgets)

## Correctness and capacity

macOS ARM64 passed **1,244 of 1,244** strict Release tests with `-Wall -Wextra -Werror`. Linux ARM64 passed **1,259 of 1,259** with the same flags on GCC 11 after a test fixture was changed to use its default initialization (`36a1790`). All five capacity tests also passed on macOS ARM64 with that change. The new tests exercise pre-seal lookup, byte and record exhaustion, exact retry, Partial append accounting, Task replacement, and independent progress. The diagnostic guard checks one committed-tail acquisition for a warm query before and after a retained prefix, with no allocation, file access, administrative gate acquisition, or prefix scan. The capacity API adds no work to an ordinary append or acknowledgment.

The benchmark uses one Session with separate order and telemetry producer Tasks, Queues, and Required Sources. Independent executables send and receive. Both revisions of the separate native comparison use identical default-budget workloads, including 64-byte direct and Publishing controls. The isolation control and pressure lanes run the 0.8.1 build with the same Queue geometry and order volume. Four rotations alternate condition order within each scenario. Every phase verifies 4,096 orders in the formal run, checking the accepted sequence and payload, delivery and processing acknowledgment. Each host verified **229,376 orders** across **24 attempts**, including **114,688** orders under pressure.

- **Record exhaustion.** Telemetry accepted and drained 4,096 publications. It had **zero record slots** and **1,048,576 bytes** remaining when the next send returned `LogFull`. Orders continued during the live burst and while telemetry repeatedly exercised the full-log rejection.
- **Byte exhaustion.** Telemetry accepted and drained 4,096 publications of 1,024 bytes. Its encoded records left **64 append bytes** and **4,096 record slots**. The next send returned `LogFull` despite the remaining record slots. Orders continued in both phases.
- **Stalled and replaced consumer.** The telemetry consumer held an unacknowledged delivery, and a second send filled its only Queue credit. The next telemetry send returned `QueueFull`. Orders completed during the stall, while the old telemetry consumer was absent, and as an independent process attached, reissued the same Required delivery and drained both telemetry frames. The measured attach-and-drain intervals included **304–599** order acknowledgments on macOS ARM64 and **273–454** on Linux ARM64.

[Archived figure · Order-path throughput and latency under telemetry pressure on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-8-producer-isolation)

## macOS ARM64 timing

The table gives median completed-order throughput in matched control and pressure attempts, plus the median of each attempt's 99th-percentile (p99) delivery and acknowledgment latency under pressure. Both latencies start when the producer offers the order. They end when the consumer receives it or records its processing acknowledgment, respectively. The maximum ACK gap is the largest interval between successive acknowledged orders within a phase. The table reports the median of those maxima.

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

The preflight and postflight logs record macOS ARM64's CPU and active processes. Four background Codex processes were using about one core each before the measured cases. The paired timing observations describe that loaded host.

### Matched native controls

The separate same-host 0.7.8 and 0.8.1 comparison covers sparse, burst, sustained, high-credit and immediate lanes. Both release builds use the same adapter and the same default-budget workloads. The expectation is stable ordinary send performance, since status sampling adds no append step.

In four initial rounds, immediate direct Required throughput fell **6.8%** by paired median (range **−8.5% to −3.2%**). Immediate Publishing None throughput fell **8.4%** (range **−41.3% to −4.0%**). An independent six-round comparison under measured background load returned mixed directions. Its paired throughput changes were **+1.0%** (range **−6.7% to +9.5%**) for immediate direct Required and **+11.1%** (range **−15.7% to +21.1%**) for immediate Publishing None. Direct Required acknowledgment p99 medians were **95.5 → 102.0 µs**, with a matched range of **−51.3% to +106.3%**. The ranges describe observed macOS ARM64 variability under the recorded load.

Strict replay verified **6 isolation smoke**, **24 formal isolation**, **30 native smoke**, **120 initial native**, and **180 repeat native** attempts. [Isolation summary](mac-isolation-comparison-summary.json) · [Four-round native summary](mac-native-comparison-summary.json) · [Six-round native summary](mac-native-confirmation-summary.json) · [Provenance](mac-provenance.json) · [Archive and restoration](ARCHIVE.md)

## Linux ARM64 timing

The Linux ARM64 isolation processes ran within CPUs 2–5. Linux ARM64 had 128 logical CPUs and reported 99.8% aggregate idle before the native comparison. The table uses the same metrics and units as the macOS ARM64 results.

| Telemetry scenario | Phase | Control throughput (k orders/s) | Pressure throughput (k orders/s) | Pressure delivery p99 (µs) | Pressure acknowledgment p99 (µs) | Pressure maximum ACK gap (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Record limit | Burst | 298.6 | 322.7 | 350.6 | 352.2 | 63.0 |
| Record limit | Exhausted | 470.1 | 449.7 | 163.9 | 164.6 | 19.8 |
| Byte limit | Burst | 315.9 | 255.1 | 322.5 | 323.4 | 193.3 |
| Byte limit | Exhausted | 464.6 | 440.6 | 169.6 | 170.4 | 21.5 |
| Consumer replacement | Stalled | 289.7 | 290.3 | 384.4 | 386.0 | 84.9 |
| Consumer replacement | Absent | 444.7 | 428.2 | 325.3 | 327.1 | 50.5 |
| Consumer replacement | Replacement | 462.6 | 444.2 | 171.9 | 172.7 | 22.3 |

The byte-limit burst reduced median paired order throughput **19.9%** (range **−47.5% to +35.7%**) and widened the longest acknowledgment gap in all four pairs (median **+192.0%**). While telemetry's held delivery awaited a replacement process, paired order acknowledgment p99 increased **71.6%** (range **+4.2% to +99.0%**). During replacement itself, the increase was **14.3%** (range **+0.8% to +47.3%**). These are pressure-versus-control results on the same 0.8.1 build. Orders continued throughout each measured interval.

In every exhaustion attempt, telemetry reported **257** `LogFull` rejections. Orders acknowledged **822–1,066** messages inside the recorded repeated-rejection interval for the record limit and **1,041–2,813** for the byte limit.

### Matched native controls

The four-round comparison exercises Spin and Linux `eventfd` under the same 0.7.8 and 0.8.1 workloads. The table reports medians of the per-attempt results for immediate 64-byte direct send and two-destination Publishing. A Publishing completion requires both destinations. A dash marks a profile without processing acknowledgment.

| Workload | Profile | Revision | Completed throughput (k messages/s) | Delivery p99 (µs) | Acknowledgment p99 (µs) |
| --- | --- | --- | ---: | ---: | ---: |
| Direct | Angaria Required | 0.7.8 | 444.7 | 188.7 | 189.5 |
| Direct | Angaria Required | 0.8.1 | 445.9 | 188.5 | 189.3 |
| Direct | Angaria None | 0.7.8 | 834.5 | 80.0 | — |
| Direct | Angaria None | 0.8.1 | 842.3 | 78.6 | — |
| Direct | nanomsg | matched adapter | 614.2 | 23.5 | — |
| Publishing | Angaria Required | 0.7.8 | 350.9 | 263.1 | 264.8 |
| Publishing | Angaria Required | 0.8.1 | 360.5 | 236.7 | 237.6 |
| Publishing | Angaria None | 0.7.8 | 523.4 | 61.9 | — |
| Publishing | Angaria None | 0.8.1 | 523.3 | 94.4 | — |
| Publishing | nanomsg | matched adapter | 274.0 | 25.4 | — |

Immediate direct Required changed **+0.1%** in paired throughput (range **−0.8% to +2.2%**). The long 64-byte Required `eventfd` lane changed **+0.2%** (range **−1.2% to +0.7%**), and the 1,024-byte high-credit Required `eventfd` lane changed **−0.5%** (range **−1.2% to −0.2%**). Immediate Publishing None delivery p99 increased **50.5%** by paired median (range **−36.3% to +287.5%**), with the direction varying between rounds.

The 256-byte sparse burst with `eventfd` and None showed a repeatable increase in the p99 upper bound from credit release to send acceptance. The median per-attempt bound rose from **50.8 µs to 69.5 µs**, with a paired median increase of **21.4%** (range **+17.6% to +103.1%**). Delivery p99 increased **28.1%** by paired median (range **−2.7% to +113.6%**) at about **8.0 k messages/s** in both revisions. The bound runs from the start of the receive that returns the relevant credit to the end of the send. The lower bound, measured from receive return, worsened in three of four pairs. The number of confirmed overlapping sends varied from **7 to 28** in the baseline and **8 to 53** in the candidate. The exact credit release time and the cause of the increase remain unresolved.

Strict replay verified **6 isolation smoke**, **24 formal isolation**, **50 native smoke**, and **200 formal native** attempts. [Isolation summary](neo-isolation-comparison-summary.json) · [Four-round native summary](neo-native-comparison-summary.json) · [Provenance](neo-provenance.json) · [Archive and restoration](ARCHIVE.md)
