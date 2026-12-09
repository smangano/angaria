# Angaria 0.10.5 native release qualification

The release suite checks the [supported policy and platform matrix](../../../docs/milestones/milestone-10-native-qualification.md). The performance measurements cover matched direct IPC, order delivery under ephemeral telemetry pressure, and a disk-limited producer whose recorded history grows independently of live Queue credit. Each comparison is within one host and workload. [Raw evidence and restoration](ARCHIVE.md)

macOS ARM64 used Apple M3 Ultra and Apple Clang 21.0. Linux ARM64 used ARM Neoverse-N1 and GCC 11.4. GitHub used an Ubuntu 24.04 Linux x86-64 runner with four AMD EPYC 9V74 vCPUs and GCC 13.3. Linux ARM64 pinned the direct transport and disk-growth actors to CPUs 2 and 3. macOS ARM64 timing started with roughly 83–86% aggregate CPU idle after checking active background processes. [Measured source](https://github.com/smangano/angaria/commit/8d756de96ba43f94ec6d10f936f71a76736bfd03) · [Hosted benchmark run](https://github.com/smangano/angaria/actions/runs/47925118901)

## Matched direct IPC

These are burst tests with one producer and one consumer. Angaria uses a reliable recorded direct Queue with 64 credits, Strict selection and Spin waiting. None returns transport credit at receipt and uses no processing acknowledgment. Required verifies the completion acknowledgment separately. The nanomsg 1.3.0 comparison uses the matched IPC workload and validates delivered content. Angaria pays the cost of recorded acceptance and recovery in both modes.

The fixed case measures 16,384 64-byte publications after 4,096 warmups. The mixed case measures 8,192 publications with interleaved 64, 129, 511 and 1,024-byte payloads after 512 warmups. Each lane ran six times with alternating workload order and rotating profile order. Delivery p99 stops at consumer receipt. Verified throughput counts completed deliveries during the measurement window. CPU time sums the producer and consumer process CPU divided by verified deliveries. Required introduces a processing acknowledgment on the receive path. Larger messages are expected to reduce saturation throughput. Ordinary Release timing used `-O3 -DNDEBUG`, warnings as errors, and runtime diagnostics disabled.

![Delivery p99 and verified throughput by host, workload and transport](transport.png)

| Host | Payload | Profile | Delivery p99 (µs) | Verified throughput (Mmsg/s) | Process CPU (ns/delivery) |
| --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Fixed 64 B | Angaria None | 34.00 | 1.464 | 1,155 |
| macOS ARM64 | Fixed 64 B | Angaria Required | 229.00 | 1.087 | 1,555 |
| macOS ARM64 | Fixed 64 B | nanomsg | 29.50 | 1.200 | 1,755 |
| macOS ARM64 | Mixed 64–1,024 B | Angaria None | 53.50 | 0.646 | 2,546 |
| macOS ARM64 | Mixed 64–1,024 B | Angaria Required | 112.50 | 0.672 | 2,485 |
| macOS ARM64 | Mixed 64–1,024 B | nanomsg | 46.00 | 0.645 | 3,162 |
| Linux ARM64 | Fixed 64 B | Angaria None | 114.98 | 0.772 | 2,583 |
| Linux ARM64 | Fixed 64 B | Angaria Required | 263.86 | 0.441 | 4,525 |
| Linux ARM64 | Fixed 64 B | nanomsg | 42.10 | 0.576 | 3,466 |
| Linux ARM64 | Mixed 64–1,024 B | Angaria None | 134.62 | 0.326 | 6,113 |
| Linux ARM64 | Mixed 64–1,024 B | Angaria Required | 387.98 | 0.274 | 7,269 |
| Linux ARM64 | Mixed 64–1,024 B | nanomsg | 41.14 | 0.347 | 5,739 |
| GitHub Linux x86-64 | Fixed 64 B | Angaria None | 53.16 | 1.488 | 1,341 |
| GitHub Linux x86-64 | Fixed 64 B | Angaria Required | 102.81 | 0.879 | 2,270 |
| GitHub Linux x86-64 | Fixed 64 B | nanomsg | 35.92 | 0.504 | 4,139 |
| GitHub Linux x86-64 | Mixed 64–1,024 B | Angaria None | 114.21 | 0.629 | 3,164 |
| GitHub Linux x86-64 | Mixed 64–1,024 B | Angaria Required | 158.53 | 0.488 | 4,084 |
| GitHub Linux x86-64 | Mixed 64–1,024 B | nanomsg | 35.73 | 0.404 | 5,003 |

On the hosted Linux x86-64 runner, the median paired changes versus nanomsg were +195.5% throughput and +55.6% delivery p99 for Angaria None with the fixed payload, and +55.6% throughput and +215.3% delivery p99 for Angaria None with the mixed payloads. Interpret the hosted results in the recorded runner environment. The per-host JSON summaries also include p99 by payload length and Required completion p99.

## Order delivery under telemetry pressure

Each host ran six alternating pairs at 25,000 offered 64-byte orders per second. Each attempt validates all 16,384 orders through four equal cycles, including closing the order Source for whole-extent reclamation and reopening it for retained readback. The recorded order producer and the ephemeral telemetry producer have separate Tasks and credit. The pressure lane fills the 64-entry telemetry Queue, verifies rejected offers, forcibly replaces the telemetry producer, and checks fresh telemetry in the new generation. Throughput includes the maintenance gaps between cycles. Delivery p99 measures actual offer to consumer receipt. The restored samples also report p99 from the scheduled offer time. The idle lane gives a baseline for maintaining order progress under the same pacing and maintenance schedule. On hosted x86-64, all six flood runs increased the paired delivery p99. The median increase was 21.8%, with individual increases of 19.0–46.6%. Median verified throughput fell from 23,856 to 23,685 orders/s under the flood. Every paired attempt completed the full workload.

| Host | Idle telemetry delivery p99 (µs) | Flood delivery p99 (µs) | Idle telemetry verified orders/s | Flood verified orders/s | Paired p99 change | Orders delivered during producer absence |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | 198.00 | 199.00 | 24,403 | 24,403 | +1.03% | 326.0 |
| Linux ARM64 | 87.14 | 89.86 | 24,291 | 24,302 | +4.42% | 252.0 |
| GitHub Linux x86-64 | 95.11 | 118.73 | 23,856 | 23,685 | +21.79% | 251.5 |

Table entries are attempt medians. All 36 composed attempts verified every order and the retained replay. The composed JSON summaries also record scheduled-offer p99, reopens, reclamation, replacement timing, peak RSS, allocated order storage and the per-generation telemetry mapping.

## Bounded live credit and growing history

macOS ARM64 and Linux ARM64 each ran two matched pairs of segmented and disk-limited recording. Each attempt validates 262,144 deliveries with 1,024-byte payloads after 2,048 warmups, eight Queue credits and 256 KiB extents. The Queue credit remains eight while recorded bytes accumulate. The disk-limited producer uses a bounded extent and index cache, and the operating system may separately retain file-backed pages. The report lists per-process resident set size (RSS) to distinguish the observed memory footprint from configured credit and mapped capacity. Segmented recording is the baseline. Disk-limited recording trades extra on-disk lookup and mapping work for a smaller live working set across a long history.

| Host | Recording profile | Delivery p99 (µs) | Verified throughput (kmsg/s) | Producer file bytes (MiB) | Allocated bytes (MiB) | Producer RSS at final live checkpoint (MiB) | Consumer RSS at final live checkpoint (MiB) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Segmented | 42.00 | 271.2 | 311.8 | 311.8 | 339.2 | 339.5 |
| macOS ARM64 | Disk-limited | 53.00 | 251.7 | 322.0 | 322.0 | 4.7 | 4.9 |
| Linux ARM64 | Segmented | 43.30 | 206.4 | 311.8 | 311.8 | 335.9 | 340.1 |
| Linux ARM64 | Disk-limited | 62.46 | 193.3 | 322.0 | 322.0 | 5.8 | 5.9 |

Each row is the median of two attempts. The file sizes include producer framing, extent padding, and the disk-limited index. The RSS checkpoints are taken at 262,144 completed deliveries, before the separate replacement and historical-read probes. Relative to segmented recording, disk-limited delivery p99 rose by 26.4% on macOS ARM64 and 44.3% on Linux ARM64. Paired verified throughput fell by 7.1% and 6.3%, respectively. Both recording modes used the same eight credits and reached the same completed count.

## Functional scope

macOS ARM64 passed 1,348 tests and Linux ARM64 passed 1,363 with one opt-in filesystem test skipped per ordinary strict suite. The suites include the five-process walkthrough, YAML, JSON and XML configuration conversion, native waits, blocked peers, recovery, replay and retention. The separate isolated-filesystem test ran on all three hosts. macOS x86-64 qualification is available by request.

| Host | Isolated filesystem | Accepted records before exhaustion |
| --- | --- | ---: |
| macOS ARM64 | 64 MiB APFS image | 956 |
| Linux ARM64 | 12 MiB private tmpfs | 168 |
| GitHub Linux x86-64 | 12 MiB private tmpfs | 168 |

On each full filesystem, the rejected send was known unaccepted and returned `LogFull`. Existing delivery and replay succeeded. After space was freed, retrying the same message ID succeeded.
